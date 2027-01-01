import glob, json, os, plistlib, re, subprocess
def walk(top):
    for base, dirs, files in os.walk(top, followlinks=False):
        for f in files:
            if f == "Info.plist": yield os.path.join(base, f)
def short(v, n=900):
    return json.dumps(v, default=lambda b: b.hex() if isinstance(b, bytes) else str(b))[:n]
print("== pilotes")
for top in ("/System/Library/Extensions", "/System/Library/DriverExtensions", "/System/Library/HIDPlugins", "/Library/Apple/System/Library"):
    for p in walk(top):
        try: d = plistlib.load(open(p, "rb"))
        except Exception: continue
        for name, perso in (d.get("IOKitPersonalities") or {}).items():
            if not isinstance(perso, dict): continue
            t = short(perso, 100000)
            if re.search(r"xbox|GIP|GameController", name + t, re.I) or (perso.get("bInterfaceSubClass") in (71, 93) and perso.get("bInterfaceClass") == 255):
                print("PILOTE", p); print("   ", name, short({k: v for k, v in perso.items() if k not in ("HIDKeyboardKeysDefined",)}, 1500))
print("== base des manettes")
base = glob.glob("/System/Library/AssetsV2/PreinstalledAssetsV2/RequiredByOs/com_apple_MobileAsset_GameController_DB1/*.asset/AssetData")
for b in base:
    for bundle in sorted(os.listdir(b)):
        print("LOT", bundle)
        f = f"{b}/{bundle}/Info.plist"
        if not os.path.exists(f): continue
        d = plistlib.load(open(f, "rb"))
        devices = d.get("Devices", [])
        print("   ", len(devices), [k for k in d.keys()][:20])
        for o in devices:
            m = o.get("IOPropertyMatch", {})
            t = short(o, 4000)
            if re.search(r"xbox|8bitdo|GIP", t, re.I): print("   MANETTE", short(o, 420))
