import glob, os, plistlib, sys
base = glob.glob("/System/Library/AssetsV2/PreinstalledAssetsV2/RequiredByOs/com_apple_MobileAsset_GameController_DB1/*.asset/AssetData")[0]
for b in ("Custom", "SDL"):
    root = f"{base}/GameControllers-{b}.bundle"
    d = plistlib.load(open(root + "/Info.plist", "rb"))
    print("==", b, {k: (v if not isinstance(v, (dict, list)) else type(v).__name__ + str(len(v))) for k, v in d.items()})
    hits = []
    def walk(o, path=""):
        if isinstance(o, dict):
            if any(isinstance(v, int) and not isinstance(v, bool) and v == 0x2dc8 for v in o.values()):
                hits.append((path, o))
            for k, v in o.items(): walk(v, path + "/" + k)
        elif isinstance(o, list):
            for i, v in enumerate(o): walk(v, path + f"[{i}]")
    walk(d)
    print(len(hits), "entrées 8BitDo")
    for path, o in hits:
        print(path, {k: (hex(v) if isinstance(v, int) and not isinstance(v, bool) else v) for k, v in o.items()})
    files = set()
    for path, o in hits:
        for v in o.values():
            if isinstance(v, str):
                for f in glob.glob(root + "/**/" + os.path.basename(v) + "*", recursive=True):
                    files.add(f)
    for f in sorted(files)[:6]:
        print("-- fichier", f.replace(root, ""))
        if os.path.isfile(f):
            try: print(str(plistlib.load(open(f, "rb")))[:6000])
            except Exception as e: print("?", e)
