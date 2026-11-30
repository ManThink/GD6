# PlatformIO pre-script: sync factory-default config JSONs out of the SPIFFS data dir.
#
# Why this exists:
#   The 5 default config JSONs live in data/ (the SPIFFS image source). They are
#   ALSO embedded into the firmware (for button factory-reset) via
#   board_build.embed_files + src/CMakeLists.txt EMBED_FILES.
#   But pointing board_build.embed_files at files INSIDE data/ makes PlatformIO
#   register a phantom SCons node under data/ with the extension stripped
#   (e.g. "data/cellular_config"), which breaks the spiffs.bin build because its
#   source IS the data/ directory ("Implicit dependency 'data\cellular_config' not found").
#
#   Fix: embed from a separate dir (.embed_gen/) OUTSIDE data/. This script keeps
#   data/ as the single source of truth and auto-copies the 5 files into
#   .embed_gen/ before every build, so editing data/ "just works" with no manual
#   sync. .embed_gen/ is gitignored (generated).
#
# Runs as: extra_scripts = pre:scripts/embed_defaults_copy.py

Import("env")

import os
import shutil

PROJECT_DIR = env.subst("$PROJECT_DIR")
SRC_DIR = os.path.join(PROJECT_DIR, "data")
GEN_DIR = os.path.join(PROJECT_DIR, ".embed_gen")

# Must match board_build.embed_files (platformio.ini) and EMBED_FILES (src/CMakeLists.txt).
FILES = [
    "global_conf.json",
    "wifi_ap.json",
    "eth_config.json",
    "cellular_config.json",
    "mqtt_bridge_config.json",
    "remote_config.json",
    "ntp_config.json",
    "wireguard_config.json",
]

os.makedirs(GEN_DIR, exist_ok=True)
synced = 0
for name in FILES:
    src = os.path.join(SRC_DIR, name)
    if not os.path.isfile(src):
        print("embed_defaults_copy: WARNING missing data/%s" % name)
        continue
    shutil.copy2(src, os.path.join(GEN_DIR, name))  # copy2 preserves mtime -> no needless rebuilds
    synced += 1
print("embed_defaults_copy: synced %d/%d default config(s) data/ -> .embed_gen/"
      % (synced, len(FILES)))
