"""SPX TTS Mini W8A8 calibration reference adapted from tiny-voca-esp32s3.

Calibration runs in float32 but
rounds and clamps exactly where the engine holds int8:

* weights: int8, symmetric, one scale per output channel (convolutions are run as
  matmuls over [x[t-1], x[t], x[t+1]] windows);
* activations entering a matmul: int8, symmetric, one static scale per tensor,
  calibrated as max|x| over calibration sentences; values beyond it saturate;
* attention: Q and K (after rotary) and V int8, scores and softmax in float,
  probabilities int8 in [0, 127] (scale 1/127);
* GELU between `expand` and `project` maps int8 to int8 (a 256-entry table on device);
* float: residual stream, LayerNorm, depthwise conv, softmax, the tiny 3-channel
  linears, duration logic and the source-filter vocoder.

Quantization points (keys of `scales`):
  <stack>.<i>.ln1 .q .k .v .attn .dw .pre .gelu   for every block of encoder/prosody/acoustic
  dur.in dur.h1     inputs of the two duration convolutions
  voc.in            input of the vocoder's harmonic and noise heads
"""
import math
import torch
from torch.nn import functional as F

GELU_MIN = -0.16997124   # min over x of x * Phi(x), at x = -0.7518


def fq(x, scale, qmax=127):
    """Fake-quantize: round to the int8 grid of `scale`, saturate at +-qmax."""
    return torch.round(x / scale).clamp(-qmax, qmax) * scale


def weight_int8(w):
    """Per-output-channel int8: returns (int8 values as float, scale per row)."""
    flat = w.reshape(w.shape[0], -1)
    scale = (flat.abs().amax(1) / 127).clamp_min(1e-12)
    return torch.round(flat / scale[:, None]).clamp(-127, 127), scale


def conv_as_matrix(w):
    """Conv1d weight [out, in, 3] -> [out, 3*in] acting on [x[t-1], x[t], x[t+1]]."""
    return w.permute(0, 2, 1).reshape(w.shape[0], -1)


def windows3(x):
    """[T, C] -> [T, 3C]: rows [x[t-1], x[t], x[t+1]] with zero padding."""
    pad = F.pad(x, (0, 0, 1, 1))
    return torch.cat((pad[:-2], pad[1:-1], pad[2:]), dim=1)


class Golden:
    def __init__(self, model, scales=None, quantize_weights=True, only=None):
        self.m = model
        self.c = model.config
        self.scales = scales            # None: calibration mode (records max|x|)
        self.observed = {}
        self.dump = None
        self.only = only                # ablation: quantize only points whose name ends with one of these
        sd = model.state_dict()
        self.w = {}                     # name -> (dequantized float weight [out, in], bias)
        for name, value in sd.items():
            if not name.endswith(".weight") or value.ndim < 2:
                continue
            base = name[:-len(".weight")]
            if base.endswith("depthwise") or value.shape[1] <= 3 or base in ("prosody_head",) or base.startswith(("tokens", "stress", "voices", "frame_voices", "languages")):
                continue
            if base == "duration.out":
                continue
            matrix = conv_as_matrix(value) if value.ndim == 3 else value
            if quantize_weights:
                q, s = weight_int8(matrix)
                matrix = q * s[:, None]
            self.w[base] = (matrix, sd[base + ".bias"])

    # ------------------------------------------------------------- helpers
    def act(self, name, x):
        if self.dump is not None:
            self.dump[name + ".float"] = x.detach().clone()
        if self.scales is None:
            self.observed[name] = max(self.observed.get(name, 0.0), float(x.abs().max()))
            return x
        if self.only is not None and not name.endswith(self.only):
            return x
        if name.endswith(".gelu"):
            # Asymmetric: GELU output lies in [GELU_MIN, max], so all 256 codes cover that range.
            # int8 code q in [-128, 127] stands for (q + 128) * scale + GELU_MIN; the engine folds
            # W . (128 * scale + GELU_MIN) into the bias of `project`.
            scale = (self.scales[name] - GELU_MIN) / 255
            code = torch.round((x - GELU_MIN) / scale).clamp(0, 255)
            if self.dump is not None:
                self.dump[name] = (code - 128).to(torch.int8)
            return code * scale + GELU_MIN
        y = fq(x, self.scales[name] / 127)
        if self.dump is not None:
            self.dump[name] = torch.round(y / (self.scales[name] / 127)).to(torch.int8)
        return y

    def linear(self, base, x):
        w, b = self.w[base]
        return x @ w.T + b

    def layer_norm(self, module, x):
        return F.layer_norm(x, (x.shape[-1],), module.weight, module.bias, module.eps)

    # ------------------------------------------------------------- blocks
    def attention(self, prefix, block, x, table):
        t, c = x.shape
        h, d = self.c.heads, c // self.c.heads
        qkv = self.linear(prefix + ".attention.qkv", self.act(prefix + ".ln1", x)).view(t, 3, h, d).permute(1, 2, 0, 3)
        cos, sin = table

        def rope(z):
            a, b = z[..., 0::2], z[..., 1::2]
            return torch.stack((a * cos - b * sin, a * sin + b * cos), dim=-1).flatten(-2)
        q = self.act(prefix + ".q", rope(qkv[0]))
        k = self.act(prefix + ".k", rope(qkv[1]))
        v = self.act(prefix + ".v", qkv[2])
        scores = q @ k.transpose(-1, -2) / math.sqrt(d)
        if self.scales is not None and (self.only is None or ".probs" in self.only):
            # Row-max scaling: the largest weight of each row is exactly 127, so diffuse
            # attention keeps its resolution; normalize by the sum of the int8 weights after.
            weights = torch.round(127 * torch.exp(scores - scores.amax(-1, keepdim=True)))
            y = (weights @ v) / weights.sum(-1, keepdim=True)
        else:
            y = scores.softmax(-1) @ v
        y = y.transpose(0, 1).reshape(t, c)
        return self.linear(prefix + ".attention.out", self.act(prefix + ".attn", y))

    def block(self, prefix, block, x, table):
        x = x + self.attention(prefix, block, self.layer_norm(block.norm1, x), table)
        y = self.layer_norm(block.norm2, x)
        dw = block.depthwise
        y = F.conv1d(y.T[None], dw.weight, dw.bias, padding=dw.padding, groups=dw.groups)[0].T
        pre = self.linear(prefix + ".expand", self.act(prefix + ".dw", y))
        g = F.gelu(self.act(prefix + ".pre", pre))
        return x + self.linear(prefix + ".project", self.act(prefix + ".gelu", g))

    def stack(self, name, x):
        module = getattr(self.m, name)
        table = self._rotary(x.shape[0])
        for i, block in enumerate(module.blocks):
            x = self.block(f"{name}.blocks.{i}", block, x, table)
            if self.dump is not None:
                self.dump[f"{name}.{i}.out"] = x.detach().clone()
        x = self.layer_norm(module.norm, x)
        if self.dump is not None:
            self.dump[f"{name}.final"] = x.detach().clone()
        return x

    def _rotary(self, t):
        width = self.c.channels // self.c.heads
        inverse = 1.0 / (10000 ** (torch.arange(0, width, 2, dtype=torch.float32) / width))
        angle = torch.arange(t, dtype=torch.float32)[:, None] * inverse[None]
        return angle.cos(), angle.sin()


    def durations(self, hidden, tokens, speed=1.0):
        d, m = self.m.duration, self.m
        x = self.linear("duration.conv1", self.act("dur.in", windows3(hidden)))
        x = self.layer_norm(d.norm1, F.gelu(x))
        x = self.linear("duration.conv2", self.act("dur.h1", windows3(x)))
        x = self.layer_norm(d.norm2, F.gelu(x))
        out = x @ d.out.weight.T + d.out.bias
        if self.dump is not None:
            self.dump["dur.out"] = out.detach().clone()
        frames = torch.round(torch.expm1(out[:, 0].clamp(0, math.log1p(400))) / speed).long().clamp_min(1)
        present = m.phone_tokens[tokens] | (out[:, 1] > 0)
        return torch.where(present, frames, torch.zeros_like(frames))
