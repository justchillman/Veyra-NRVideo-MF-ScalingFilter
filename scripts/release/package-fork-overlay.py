#!/usr/bin/env python3
"""Build the fork overlay ZIP from a built stage; it contains only fork-built files.

Never includes upstream/third-party runtimes. Inputs are verified against the pinned
official donor ZIP; each replaced file's donor hash is recorded in the manifest.
"""
import argparse, hashlib, json, shutil, zipfile
from pathlib import Path

# The official 2.2.5 packages. The files this fork replaces are byte-identical in both; only the GPU runtimes differ.
DONORS = {"NVIDIA": "33570e6958582fc73304f470ec5e0d1b88c1d7225cb042a5ee521b286eca5e4e",
          "AMD": "64e59f6b8cddc4e131ef4b3237a3198965ffe9f8728fc97e6f1b4c491b5f1b52"}


def for_flavor(text, flavor):
    """The fork notices name the NVIDIA donor; the AMD package names its own."""
    if flavor == "NVIDIA":
        return text
    for a, b in ((DONORS["NVIDIA"], DONORS[flavor]), ("Veyra-2.2.5-NVIDIA", f"Veyra-2.2.5-{flavor}"),
                 ("2.2.5 (NVIDIA portable package)", f"2.2.5 ({flavor} portable package)"),
                 ("2.2.5 NVIDIA ZIP", f"2.2.5 {flavor} ZIP"),
                 ("Only the NVIDIA 2.2.5 portable package is supported.", f"Only the {flavor} 2.2.5 portable package is supported.")):
        text = text.replace(a, b)
    return text + (f"\n**{flavor} package:** the fork files are the same as in the NVIDIA package. The maintainer has no {flavor} GPU: "
                   f"nothing here was run on {flavor} hardware.\n")


def sha(path_or_bytes):
    if isinstance(path_or_bytes, bytes):
        return hashlib.sha256(path_or_bytes).hexdigest()
    with path_or_bytes.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--donor", type=Path, required=True)
    ap.add_argument("--flavor", choices=sorted(DONORS), default="NVIDIA")
    ap.add_argument("--player", type=Path, required=True)
    ap.add_argument("--launcher", type=Path, required=True)
    ap.add_argument("--repo", type=Path, required=True)
    ap.add_argument("--built-shaders", type=Path, required=True,
                    help="Directory of DXIL files from the same build as --player")
    ap.add_argument("--commit", required=True)
    ap.add_argument("--version", required=True)
    ap.add_argument("--out", type=Path, required=True)
    a = ap.parse_args()
    DONOR, ROOT = DONORS[a.flavor], f"Veyra-2.2.5-{a.flavor}-win64-portable"
    if sha(a.donor) != DONOR:
        raise SystemExit("donor ZIP hash mismatch")
    sources = {"app/veyra_qml_ui.exe": a.player, "Veyra.exe": a.launcher}
    # Every QML file of the fork; only those that differ from the donor's end up in the overlay (below).
    # (a fixed list missed DialogLayer/LiveTranslationDialog/VButton, changed by the live translation work)
    for qml in sorted((a.repo / "qml/Veyra").glob("*.qml")):
        sources[f"app/qml/Veyra/{qml.name}"] = qml
    shaders = sorted(a.built_shaders.rglob("*.dxil"))
    required = {"PresentScaling_ps.dxil", "PresentAdaptiveScaling_ps.dxil",
                "PresentAdvanced_ps.dxil", "PresentAdaptiveAdvanced_ps.dxil"}
    required.update(f"AdvancedAnime4K{i}.dxil" for i in range(8))
    required.update(f"AdvancedScaleFx{i}.dxil" for i in range(5))
    required.update(f"AdvancedRetro2x{i}.dxil" for i in range(5))
    required.update({"AdvancedXbrz0.dxil", "CaptureDeband.dxil"})
    # shaders changed by the 2.2.6 backports (NR anti-flicker tiers, centred chroma siting)
    required.update({"NrTemporal.dxil", "NrTemporalReduce.dxil", "Yuy2ToLinear.dxil", "PackedCaptureToLinear.dxil"})
    if not required.issubset({p.relative_to(a.built_shaders).as_posix() for p in shaders}):
        raise SystemExit("incomplete scaling shader set")
    for shader in shaders:
        sources[f"app/shaders/{shader.relative_to(a.built_shaders).as_posix()}"] = shader
    sources.update({"app/THIRD_PARTY_NOTICES.md": a.repo / "THIRD_PARTY_NOTICES.md",
                    "app/i18n/catalog.json": a.repo / "i18n/catalog.json",
                    "app/docs/PRESENTATION_SCALING_FILTERS.md": a.repo / "docs/PRESENTATION_SCALING_FILTERS.md"})
    rows = []
    with zipfile.ZipFile(a.donor) as z:
        donor_entries = set(z.namelist())
        for rel, src in sorted(sources.items()):
            if not src.is_file():
                raise SystemExit(f"missing input: {src}")
            original = f"{ROOT}/{rel}"
            replaces = sha(z.read(original)) if original in donor_entries else None
            digest = sha(src)
            if replaces != digest:
                rows.append({"path": rel, "size": src.stat().st_size, "sha256": digest, "replaces": replaces})
    manifest = {"schema": 1, "forkVersion": a.version, "sourceCommit": a.commit,
                "baseArchiveName": f"{ROOT}.zip", "baseArchiveSha256": DONOR, "baseRootFolder": ROOT, "files": rows}
    if a.out.exists():
        raise SystemExit("output exists")
    stage = a.out.with_suffix(".stage")
    shutil.rmtree(stage, ignore_errors=True)
    for row in rows:
        rel = row["path"]
        t = stage / "files" / rel
        t.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(sources[rel], t)
    here = Path(__file__).resolve().parent
    shutil.copy2(here / "Apply-Veyra-MF-Overlay.ps1", stage / "Apply-Veyra-MF-Overlay.ps1")
    (stage / "FORK-NOTICE.md").write_bytes(for_flavor((here / "FORK-NOTICE.md").read_bytes().decode("utf-8"), a.flavor).encode("utf-8"))
    shutil.copy2(a.repo / "LICENSE", stage / "LICENSE")
    (stage / "OVERLAY-MANIFEST.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8", newline="\n")
    with zipfile.ZipFile(a.out, "w", zipfile.ZIP_DEFLATED) as z:
        for p in sorted(stage.rglob("*")):
            if p.is_file():
                z.write(p, p.relative_to(stage).as_posix())
    shutil.rmtree(stage)
    print(f"{a.out} {sha(a.out)} files={len(rows)}")


if __name__ == "__main__":
    main()
