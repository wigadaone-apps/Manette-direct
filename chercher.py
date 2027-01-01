import glob, json, os, plistlib
base = glob.glob("/System/Library/AssetsV2/PreinstalledAssetsV2/RequiredByOs/com_apple_MobileAsset_GameController_DB1/*.asset/AssetData")[0]
root = f"{base}/GameControllers-Custom.bundle"
d = plistlib.load(open(root + "/Info.plist", "rb"))
for o in d["Devices"]:
    if o.get("IOPropertyMatch", {}).get("VendorID") == 0x2dc8:
        print("MANETTE", hex(o["IOPropertyMatch"]["ProductID"]), o["IOPropertyMatch"].get("VersionNumber"), o["Identifier"], o["Personalities"])
for n in ("Ultimate3E/Default", "Ultimate3ModeForXbox/Default"):
    t = plistlib.load(open(f"{root}/Personalities/8BitDo/{n}.plist", "rb"))
    print("PERSO", n, list(t.keys()), {k: v for k, v in t.items() if not isinstance(v, (dict, list))})
    m = t.get("Model", {})
    for e in m.get("Driver", {}).get("Elements", []): print("ELEMENT", json.dumps(e, default=str)[:300])
    for k, v in m.items():
        if k != "Driver": print("MODELE", k, json.dumps(v, default=str)[:5000])
