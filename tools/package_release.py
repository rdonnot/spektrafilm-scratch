"""Build the release zip: dist/SpektraFilm-SPA-<version>-win64.zip.

  python -I tools/package_release.py [--config Release]

Run build.bat --release first. The zip holds one folder, SpektraFilm/, laid out exactly like
C:\\ProgramData\\Assimilator\\plugin64\\SpektraFilm, plus the licence, notices and README.
"""
import argparse, hashlib, os, re, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def version():
    with open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8") as f:
        m = re.search(r"project\(\s*SpektraFilmSpa\s+VERSION\s+([0-9.]+)", f.read())
    if not m:
        sys.exit("version not found in CMakeLists.txt")
    return m.group(1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", default="Release")
    args = ap.parse_args()

    build = os.path.join(ROOT, "build")
    out_dir = os.path.join(build, args.config)
    spv_dir = os.path.join(build, "shaders")
    files = [(os.path.join(out_dir, "SpektraFilm.spa"), "SpektraFilm.spa")]
    for name in ("SpektraHanatos2025Spectra.f32", "SpektraOutputGamutCompression.f32"):
        files.append((os.path.join(ROOT, "core", "generated", name), name))
    spvs = sorted(n for n in os.listdir(spv_dir) if n.endswith(".spv")) if os.path.isdir(spv_dir) else []
    if len(spvs) != 12:
        sys.exit(f"expected 12 shaders in {spv_dir}, found {len(spvs)}: run build.bat --release")
    files += [(os.path.join(spv_dir, n), "shaders/" + n) for n in spvs]
    for doc in ("LICENSE", "THIRD_PARTY_NOTICES.md", "README.md"):
        files.append((os.path.join(ROOT, doc), doc))
    for src, _ in files:
        if not os.path.isfile(src):
            sys.exit(f"missing {src}")

    os.makedirs(os.path.join(ROOT, "dist"), exist_ok=True)
    zip_path = os.path.join(ROOT, "dist", f"SpektraFilm-SPA-{version()}-win64.zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as z:
        for src, rel in files:
            z.write(src, "SpektraFilm/" + rel)
    h = hashlib.sha256(open(zip_path, "rb").read()).hexdigest()
    print(f"{zip_path}\n{len(files)} files, sha256 {h}")


if __name__ == "__main__":
    main()
