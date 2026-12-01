"""Check the released files and their links."""
import csv
import hashlib
import json
from pathlib import Path
import re
import urllib.parse
import zipfile

root = Path(__file__).resolve().parents[1]


def sha256(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest()


for manifest in (root / "Manufacturing/Release SHA256SUMS.txt", root / "Firmware/Images/SHA256SUMS.txt",
                 root / "Software/Signal Bench/SHA256SUMS.txt"):
    for line in manifest.read_text().splitlines():
        digest, name = line.split("  ", 1)
        assert sha256(manifest.parent / name) == digest, name

manufacturing = root / "Manufacturing"
with zipfile.ZipFile(manufacturing / "FDS1010-Rev-E1-Budget-JLCPCB.zip") as archive:
    assert archive.testzip() is None
    suffixes = {Path(name).suffix.lower() for name in archive.namelist()}
    assert {".gbl", ".gtl", ".gts", ".gbs", ".gto", ".gbo", ".gm1", ".drl"} <= suffixes

with (manufacturing / "Complete DigiKey Order.csv").open(newline="") as stream:
    basket = {row["DigiKey Part Number"]: int(row["Quantity"]) for row in csv.DictReader(stream)}
with (manufacturing / "UPLOAD TO DIGIKEY.txt").open(newline="") as stream:
    upload = {row["DigiKey Part Number"]: int(row["Quantity"]) for row in csv.DictReader(stream, delimiter="\t")}
assert basket == upload and len(basket) == 22 and sum(basket.values()) == 65

pcb_roots = [root / name for name in ("Devboard E PCB", "Devboard Rev E PCB") if (root / name).is_dir()]
assert len(pcb_roots) == 1, "Expected one Rev E PCB project folder"
pcb = pcb_roots[0] / "FDS1010_Budget_E.kicad_pcb"
models = re.findall(r'\(model "\$\{KIPRJMOD\}/([^"]+)"', pcb.read_text())
assert len(models) == 27 and all((pcb.parent / model).is_file() for model in models)

print_projects = [root / path for path in ("Devboard Enclosure Final.3mf", "Mechanical Enclosure/Devboard Enclosure Final.3mf")
                  if (root / path).is_file()]
assert len(print_projects) == 1, "Expected one current Devboard enclosure print project"
with zipfile.ZipFile(print_projects[0]) as archive:
    assert archive.testzip() is None
    assert {"3D/3dmodel.model", "Metadata/project_settings.config"} <= set(archive.namelist())

for catalog in (root / "Software/Signal Bench/Signal Bench/Assets.xcassets").rglob("Contents.json"):
    for item in json.loads(catalog.read_text()).get("images", []):
        if "filename" in item:
            assert (catalog.parent / item["filename"]).is_file(), catalog

for document in root.rglob("*.md"):
    if any(part.startswith(".") for part in document.relative_to(root).parts):
        continue
    for raw in re.findall(r"\]\(([^\s)]+)\)", document.read_text()):
        parsed = urllib.parse.urlsplit(raw)
        if parsed.scheme or not parsed.path:
            continue
        target = (document.parent / urllib.parse.unquote(parsed.path)).resolve()
        assert target.is_relative_to(root) and target.exists(), (document.relative_to(root), raw)

print("PASS: release hashes, Gerbers, parts basket, PCB models, enclosure, app images and links")
