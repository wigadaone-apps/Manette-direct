import glob, json, os, plistlib
base = glob.glob("/System/Library/AssetsV2/PreinstalledAssetsV2/RequiredByOs/com_apple_MobileAsset_GameController_DB1/*.asset/AssetData")[0]
root = f"{base}/GameControllers-Custom.bundle"
d = plistlib.load(open(root + "/Info.plist", "rb"))
for o in d["Devices"]:
    if o.get("IOPropertyMatch", {}).get("ProductID") == 0x202f:
        print("ULTIMATE3", json.dumps(o, default=str))
        for v in o.values():
            if isinstance(v, str):
                for f in glob.glob(root + "/**/" + v, recursive=True) + glob.glob(root + "/**/" + v + ".plist", recursive=True) + glob.glob(root + "/" + v + "/**", recursive=True):
                    if os.path.isfile(f):
                        t = json.dumps(plistlib.load(open(f, "rb")), default=str)
                        print("FICHIER", f.replace(root, ""), len(t))
                        for i in range(0, len(t), 3000): print("PLIST", t[i:i+3000])
print(sorted(os.path.relpath(f, root) for f in glob.glob(root + "/Personalities/8BitDo/**/*.plist", recursive=True)))
