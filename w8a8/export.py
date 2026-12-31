"""Export the bilingual SPX TTS Mini checkpoint for the tiled W8A8 board backend."""
import argparse
import hashlib
import json
import struct
import sys
from collections import defaultdict
from pathlib import Path

import numpy as np
import torch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from spx_tts.tiny_voca import text
from spx_tts.tiny_voca.config import Config
from spx_tts.tiny_voca.model import TinyVoca
from tvq import Golden, conv_as_matrix, weight_int8

TENSOR_TYPES = {np.dtype("float32"): 0, np.dtype("int8"): 1, np.dtype("int32"): 2}


def write_container(path, tensors):
    offset = (16 + 96 * len(tensors) + 15) & ~15
    with path.open("wb") as stream:
        stream.write(struct.pack("<4sIII", b"TVQ1", 1, len(tensors), 0))
        for name, tensor in tensors.items():
            if len(name) >= 64 or tensor.ndim > 4:
                raise ValueError(name)
            shape = (*tensor.shape, *((1,) * (4 - tensor.ndim)))
            stream.write(struct.pack("<64sII4III", name.encode(), TENSOR_TYPES[tensor.dtype],
                                     tensor.ndim, *shape, offset, tensor.nbytes))
            offset = (offset + tensor.nbytes + 15) & ~15
        for tensor in tensors.values():
            stream.write(bytes(-stream.tell() % 16))
            stream.write(tensor.tobytes())


def tile16(matrix):
    rows, width = matrix.shape
    padded = np.zeros(((rows + 15) // 16 * 16, width), dtype=np.int8)
    padded[:rows] = matrix
    return np.ascontiguousarray(padded.reshape(-1, 16, width).transpose(0, 2, 1))


def project_preload(weights, codes):
    results = []
    for w, x in zip(np.hsplit(weights, 2), np.split(codes, 2), strict=True):
        sums = np.cumsum(w.astype(np.float64) * x, axis=1)
        midpoint = (np.maximum(0, sums.max(1)) + np.minimum(0, sums.min(1))) * -0.5
        results.append(np.rint(midpoint).astype(np.int32))
    return np.stack(results)


class Calibration(Golden):
    def residual(self, name, x):
        h = self.linear(name + ".expand", self.act(name + ".in", x))
        return self.linear(name + ".project", self.act(name + ".silu", torch.nn.functional.silu(h)))

    @torch.inference_mode()
    def synthesize(self, ids, stress, *, dump=False):
        self.dump = {} if dump else None
        m = self.m
        tokens = torch.as_tensor(ids, dtype=torch.long)
        stress = torch.as_tensor(stress, dtype=torch.long)
        language = m.language_ids(tokens[None])[0]
        encoded = m.tokens(tokens) + m.stress(stress) + m.voices.weight[0] + m.languages(language)
        hidden = self.stack("encoder", encoded)
        hidden += self.residual("text_residual", hidden)
        durations = self.durations(hidden, tokens, 0.94)
        durations[language_markers(tokens)] = 0
        if durations.sum() < 1:
            raise ValueError("Calibration item has no acoustic frames")
        frames, _, _ = m.expand(hidden[None], durations[None], torch.ones_like(tokens[None], dtype=torch.bool),
                                torch.zeros(1, dtype=torch.long))
        prosody_hidden = self.stack("prosody_stack", frames[0])
        prosody_hidden += self.residual("prosody_residual", prosody_hidden)
        prosody = m.prosody_head(prosody_hidden)
        owner = torch.searchsorted(durations.cumsum(0), torch.arange(len(prosody)), right=True)
        vowel = m.vowel_tokens[tokens][owner]
        prosody[:, 1] = torch.where(vowel, prosody[:, 1].clamp_min(2.0), prosody[:, 1])
        acoustic = self.stack("acoustic_stack", prosody_hidden + m.prosody_projection(m.hard_prosody(prosody)))
        self.act("voc.in", acoustic)
        for name in ("vocoder.harmonic_residual", "vocoder.noise_residual"):
            self.residual(name, acoustic)
        return durations, prosody


def language_markers(tokens):
    return (tokens == text.SYMBOL_TO_ID["<lang:zh>"]) | (tokens == text.SYMBOL_TO_ID["<lang:en>"])


@torch.inference_mode()
def export(args):
    if args.output.suffix != ".bin" or args.output.resolve() in (args.checkpoint.resolve(),args.manifest.resolve()):
        raise ValueError("Choose a separate .bin output path")
    torch.set_num_threads(3)
    from safetensors.torch import load_file
    config=Config.from_dict(json.loads(args.checkpoint.with_name('config.json').read_text()))
    model=TinyVoca(config).eval()
    model.load_state_dict(load_file(str(args.checkpoint)))
    if sum(p.numel() for p in model.parameters()) != 4997297 or config.vocab_size != 407:
        raise ValueError("Incompatible SPX TTS Mini checkpoint")
    records = [json.loads(line) for line in args.manifest.read_text().splitlines()]
    rows = [(r["tokens"], r["stress"]) for r in records]
    counts = len(rows)
    print(f"Calibrating {len(rows)} bilingual annotations", flush=True)
    if not rows:
        raise ValueError("Empty calibration set")
    golden = Calibration(model)
    for ids, stress in rows:
        golden.synthesize(ids, stress)
    golden.scales = {name: max(value, 1e-5) for name, value in golden.observed.items()}
    sums, counts_per_layer = {}, defaultdict(int)
    for ids, stress in rows:
        golden.synthesize(ids, stress, dump=True)
        for name, codes in golden.dump.items():
            if not name.endswith(".gelu") or codes.dtype != torch.int8:
                continue
            key = name.removesuffix(".gelu") + ".project"
            total = codes.double().sum(0).numpy()
            sums[key] = sums.get(key, 0) + total
            counts_per_layer[key] += len(codes)

    tensors = {}
    state = model.state_dict()
    for name in golden.w:
        weight = state[name + ".weight"]
        matrix = conv_as_matrix(weight) if weight.ndim == 3 else weight
        q, scale = weight_int8(matrix)
        q = q.numpy().astype(np.int8)
        tensors[name + ".wq"] = tile16(q)
        tensors[name + ".ws"] = scale.numpy()
        tensors[name + ".b"] = state[name + ".bias"].numpy()
        if name.endswith(".project") and ".blocks." in name:
            tensors[name + ".pre"] = project_preload(q, sums[name] / counts_per_layer[name])
    for name, value in golden.scales.items():
        tensors[name + ".max"] = np.array([value], np.float32)
    for name, tensor in state.items():
        if name.rsplit(".", 1)[0] not in golden.w and not name.startswith("tone."):
            tensors[name] = tensor.float().numpy()
    tensors["spx.meta"] = np.array([config.vocab_size, config.stress_levels, len(config.speakers),
                                    text.SYMBOL_TO_ID["<lang:zh>"], text.SYMBOL_TO_ID["<lang:en>"],
                                    text.SYMBOL_TO_ID[text.SP], text.SYMBOL_TO_ID[","]], np.int32)
    tensors["spx.phone_kind"] = (model.phone_tokens.to(torch.int8)
                                 + model.vowel_tokens.to(torch.int8)).numpy()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    write_container(args.output, tensors)
    with args.checkpoint.open("rb") as stream:
        checkpoint_sha = hashlib.file_digest(stream, "sha256").hexdigest()
    report = {"checkpoint": args.checkpoint.name, "checkpoint_sha256": checkpoint_sha,
              "parameter_count": sum(p.numel() for p in model.parameters()), "calibration": counts,
              "bytes": args.output.stat().st_size, "activation_points": len(golden.scales)}
    report['sha256'] = hashlib.sha256(args.output.read_bytes()).hexdigest()
    print(report, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checkpoint", type=Path)
    parser.add_argument("--manifest", type=Path, default=Path(__file__).with_name("calibration.jsonl"))
    parser.add_argument("output", type=Path)
    export(parser.parse_args())
