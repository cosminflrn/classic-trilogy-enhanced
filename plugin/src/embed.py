# Run by CI before the plugin is compiled: assets/defaults/*.set -> plugin/out/defaults.h (our settings files, so the
# in-game "Restore defaults" can put our values back). III/VC files are stored decoded, i.e. as the game holds them.
import os, sys
root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "plugin", "out", "defaults.h")
with open(out, "w") as f:
    for name in ("gta3", "gta_vc", "gta_sa"):
        data = open(os.path.join(root, "assets", "defaults", name + ".set"), "rb").read()
        f.write("static const unsigned char g_def_%s[] = {%s};\n" % (name, ",".join(str(b) for b in data)))
