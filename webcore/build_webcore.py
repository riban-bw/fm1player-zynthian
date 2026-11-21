#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Ronald Summers and contributors
# Builds an fm1-base app (a firmware repository with app/fm1.toml and base/ = fm1-base) as an FM-1 core, <id>.fm1core,
# natively: fm1-base's own build.py --web compiles the app and its browser emulator (web/emu/emu_web.c over the host
# simulator) with emcc; a stand-in "emcc" (emcc_native.py) turns those commands into the machine's compiler and links
# a shared module with the shim (fm1web_shim.c) that makes it a core.
#   build_webcore.py REPO_DIR ID "NAME" VERSION URL LICENSE OUT_DIR [CREDITS]
import os, shutil, subprocess, sys
repo, cid, name, version, url, lic, out = [os.path.abspath(sys.argv[1])] + sys.argv[2:8]
credits = sys.argv[8] if len(sys.argv) > 8 else ""
here = os.path.dirname(os.path.abspath(__file__))
app = os.path.join(repo, "app")
base = os.path.join(repo, "base")
if not os.path.isdir(app) or not os.path.isdir(os.path.join(base, "tools")):
    sys.exit("%s: not an fm1-base app (app/ and base/tools missing: git submodule update --init --recursive)" % repo)
bin_dir = os.path.join(repo, "build", "emcc-native-bin")
os.makedirs(bin_dir, exist_ok=True)
shutil.copy(os.path.join(here, "emcc_native.py"), os.path.join(bin_dir, "emcc"))
os.chmod(os.path.join(bin_dir, "emcc"), 0o755)
env = dict(os.environ, PATH=bin_dir + os.pathsep + os.environ["PATH"], FM1WEB_SHIM=os.path.join(here, "fm1web_shim.c"),
           FM1WEB_API=os.path.join(here, ".."), FM1WEB_OUT=os.path.abspath(out),
           FM1WEB_DEFS="|".join(["-DFM1WEB_ID=\"%s\"" % cid, "-DFM1WEB_NAME=\"%s\"" % name, "-DFM1WEB_VERSION=\"%s\"" % version,
                                 "-DFM1WEB_URL=\"%s\"" % url, "-DFM1WEB_LICENSE=\"%s\"" % lic,
                                 "-DFM1WEB_CREDITS=%s" % ('"%s"' % credits.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") if credits else "0")]))
os.makedirs(out, exist_ok=True)
r = subprocess.run([sys.executable, os.path.join(base, "tools", "build.py"), app, "--web"], env=env, capture_output=True, text=True)
# (its last step, the wasm post-link, reports a missing app.wasm: the core is already written by then)
dst = os.path.join(out, cid + ".fm1core")
if not os.path.exists(dst):
    sys.stderr.write(r.stdout[-3000:] + r.stderr[-3000:])
    sys.exit("build_webcore: %s was not produced (build.py exit %d)" % (dst, r.returncode))
print("core    ", dst)
