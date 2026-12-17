#!/bin/sh
# Steam Cloud sync of the game's home (linux/host/host_cloud.cpp) between two devices, against a stand-in
# steamclient.so (fake_steamclient.cpp). Runs natively with g++ or clang++; run it as a normal user (root reads any file).
#   sh linux/tests/cloud_test.sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
CXX=${CXX:-c++}
W=$(mktemp -d)
trap 'chmod -R u+rwx "$W"; rm -rf "$W"' EXIT
"$CXX" -std=c++20 -O1 -shared -fPIC -o "$W/steamclient.so" "$here/fake_steamclient.cpp"
"$CXX" -std=c++20 -O1 -Wall -Wextra -I"$here/../host" -o "$W/driver" "$here/cloud_driver.cpp" "$here/../host/host_cloud.cpp" -ldl
export MACHLATOR_STEAM_LIBDIR="$W" SteamAppId=1 FAKE_CLOUD_DIR="$W/cloud"
G="Library/Application Support/com.example.game"
failed=0
check() {  # description, condition
    if eval "$2"; then echo "ok    $1"; else echo "FAIL  $1"; failed=1; fi
}
reset() { rm -rf "$W/A" "$W/B" "$W/cloud"; mkdir -p "$W/cloud"; }
# One game session: device, Steam's state at the start and at the end (ok, no_user, read_fail, damaged), what the game does.
run() { "$W/driver" "$W/$1" "$2" "$3" "$4" 2>>"$W/log"; }

# A device that never took the cloud's copy must not replace it: another device's saves would be deleted with it.
for mode in no_user read_fail damaged; do
    reset
    run A ok ok "mkdir -p '$W/A/home/$G' && echo progress > '$W/A/home/$G/save.dat'"
    run B "$mode" ok "mkdir -p '$W/B/home/Library/Preferences' && echo prefs > '$W/B/home/Library/Preferences/p.plist'"
    run A ok ok true
    check "B starts with Steam '$mode': A keeps its save" "[ \"\$(cat '$W/A/home/$G/save.dat' 2>/dev/null)\" = progress ]"
    check "B starts with Steam '$mode': B's home is kept as a conflict file" "ls '$W/B' | grep -q cloud-conflict"
done

reset
run A ok ok "mkdir -p '$W/A/home/$G' && echo one > '$W/A/home/$G/save.dat'"
run B ok ok "echo two > '$W/B/home/$G/save.dat'"
run A ok ok true
check "a save made on B reaches A" "[ \"\$(cat '$W/A/home/$G/save.dat')\" = two ]"
check "A keeps a backup of its home before taking the cloud's copy" "[ -s '$W/A/cloud-backup.mlrcloud' ]"

run B ok ok "rm '$W/B/home/$G/save.dat' && echo x > '$W/B/home/$G/other.dat'"
run A ok ok true
check "a save deleted on B is deleted on A" "[ ! -e '$W/A/home/$G/save.dat' ] && [ -e '$W/A/home/$G/other.dat' ]"

before=$(cat "$W/cloud/machlator-home.mlrcloud" | cksum)
run A ok ok "echo y > '$W/A/home/$G/other.dat' && echo z > '$W/A/home/$G/locked.dat' && chmod 000 '$W/A/home/$G/locked.dat'"
check "a file that cannot be read stops the upload" "[ \"\$(cat '$W/cloud/machlator-home.mlrcloud' | cksum)\" = \"$before\" ]"

[ "$failed" = 0 ] || { echo "--- log"; cat "$W/log"; exit 1; }
