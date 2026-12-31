"""Collect only the assets needed for a static, offline-capable speech engine."""
import hashlib
import json
from pathlib import Path
from shutil import copyfile, which
import subprocess
import sys

here = Path(__file__).resolve().parent
root = here.parents[1]
web = root / "build/playground"
front = root / "spx_tts_frontend"
sys.path.insert(0, str(root))
from spx_tts_frontend.download import ASSETS

for filename, digest in ASSETS.items():
    if hashlib.sha256((front / filename).read_bytes()).hexdigest() != digest:
        raise SystemExit(f"Check the frontend asset {filename}")

voices = json.loads((root / "voices.json").read_text())
modes = {
    "w8a8": (".w8a8.bin", "w8a8_sha256"),
    "int8": (".int8.safetensors", "int8_sha256"),
    "fp32": (".safetensors", "sha256"),
}
for voice, metadata in voices.items():
    for suffix, key in modes.values():
        path = root / (voice + suffix)
        if hashlib.sha256(path.read_bytes()).hexdigest() != metadata[key]:
            raise SystemExit(f"Check the weights for {path.name}")
        copyfile(path, web / path.name)

# Bundle both entry points to avoid dependency on the host's JS module MIME types.
obj = root / "build/web-objects"
for entry, output in [("worker.js", "worker.txt"), ("app.js", "app.js")]:
    subprocess.run(["esbuild", entry, "--bundle", "--format=esm", "--target=es2022",
                    "--loader:.jsonl=text", "--minify", "--outfile=" + str(obj / output)],
                   cwd=here, check=True)
sizes = {name: (web / name).stat().st_size for name in ["engine.wasm", *(
    voice + suffix for voice in voices for suffix, _ in modes.values())]}
html = (here / "index.html").read_text()
html = html.replace('<div class="studio">', f"""<div id="transfer" hidden data-sizes='{json.dumps(sizes)}'>
      <div class="line"><strong id="transferLabel"></strong><span id="transferSize"></span></div>
      <progress max="1" aria-labelledby="transferLabel"></progress>
    </div>
    <div class="studio">""")
html = html.replace('<html lang="en">', '<html lang="en" data-runtime="browser">')
html = html.replace('  <script src="./locale.js" defer></script>\n', '')
html = html.replace('  <script type="module" src="./app.js"></script>\n', '')
bundle = (root / "examples/locale.js").read_text() + "\n" + (obj / "app.js").read_text()
html = html.replace("</body>", '<script type="module">\n' + bundle + '\n</script>\n</body>')
(web / "index.html").write_text(html)
copyfile(here / "style.css", web / "style.css")
for path in ("examples/esp32/mark.svg", "LICENSE"):
    copyfile(root / path, web / Path(path).name)
licenses = ["NOTICE", "w8a8/src/UPSTREAM.md", "w8a8/src/LICENSE",
            "spx_tts_frontend/NOTICE.md", "spx_tts_frontend/LICENSE"]
emcc = which("emcc")
if emcc:
    em_license = Path(emcc).resolve().parent / "LICENSE"
    if em_license.is_file():
        licenses.append(em_license)
with (web / "NOTICE.txt").open("w") as out:
    included = set()
    for name in licenses:
        content = (root / name).read_text().strip()
        if content not in included:
            print("Emscripten" if isinstance(name, Path) else name, content, "", sep="\n\n", file=out)
            included.add(content)
(web / "README.md").write_text("""---
title: SPX TTS Mini
emoji: 🎙️
colorFrom: blue
colorTo: indigo
sdk: static
app_file: index.html
models:
  - SurdAI/spx-tts-mini
short_description: Four voices for Mandarin and English in your browser
license: other
license_name: polyform-noncommercial-1.0.0
license_link: https://huggingface.co/SurdAI/spx-tts-mini/blob/main/LICENSE
---

# SPX TTS Mini

Choose a voice, enter Mandarin, English or mixed text, and generate a 24 kHz WAV.
INT8 is the default. FP32 and W8A8 are also available. Long passages stream as you listen.

The player downloads the selected weights and runs on your CPU using WebAssembly.
Your text and generated audio stay in the browser.

[Model](https://huggingface.co/SurdAI/spx-tts-mini) · [Playground source](https://github.com/Surd-AI-Research/spx-tts-mini/tree/main/examples/playground) · [SurdAI](https://surdai.com/en/blog/spx-tts-preview)

See [LICENSE](./LICENSE) and [notices](./NOTICE.txt) for terms.
For commercial licensing, email [contact@surdai.com](mailto:contact@surdai.com).
""")
print(f"Static playground built in {web}")
