#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds the launcher app and its disk image into work/release. Nothing from the game goes in.
# KIT is a copy of the kit folder inside "Need for Speed Classics" 0.2.1 (GPL-3.0-or-later), or inside "Stunt Track Driver":
# https://github.com/PatrickWalshCreates/nfs-classics-pc-recompile
set -euo pipefail
cd "$(dirname "$0")/../.."
KIT="${KIT:-work/kit}"
grep -q 'for Mac 0.2.1 (5c33886)' "$KIT/SOURCE.txt" || { echo "This needs kit 0.2.1 (set KIT)"; exit 1; }
out=work/release; name='Buzz Lightyear to the Rescue'; L=Shared/Launcher
mkdir -p "$out" work/modules
stage=$(mktemp -d "$out/stage.XXXXXX"); app="$stage/$name.app"; res="$app/Contents/Resources"
mkdir -p "$app/Contents/MacOS" "$res/kit" "$res/port/tools"
swiftc -O -swift-version 5 -target arm64-apple-macos15 -module-cache-path "$PWD/work/modules" \
  $L/{main,Library,Art}.swift -o "$app/Contents/MacOS/BuzzToTheRescue"
cp $L/Info.plist "$app/Contents/"
copy() { rsync -a --exclude __pycache__ --exclude .DS_Store "$@"; }
for part in recomp runtime overlay lib Frameworks licenses COPYING NOTICE SOURCE.txt THIRD_PARTY_NOTICES.md; do
  copy "$KIT/$part" "$res/kit/"
done
for part in games recomp runtime; do copy "Shared/$part" "$res/port/"; done
cp Shared/tools/iso9660.py "$res/port/tools/"
cp $L/discs.json "$res/port/"; cp $L/build_game.py "$res/"; cp "$KIT/COPYING" "$res/LICENSE.txt"; cp Shared/NOTICE "$res/NOTICE.txt"
xattr -cr "$app"
# A launcher whose build inputs differ from those of an installed game offers to update it.
build=$(cd "$res" && find port kit/recomp kit/lib build_game.py -type f | LC_ALL=C sort | tr '\n' '\0' | xargs -0 shasum -a 256 | shasum -a 256 | cut -c1-12)
sed -i '' "1s/\"build\": \"[^\"]*\"/\"build\": \"$build\"/" "$res/port/discs.json"
icons="$stage/AppIcon.iconset"; mkdir "$icons"
"$app/Contents/MacOS/BuzzToTheRescue" --icon "$stage/icon.png"
for n in 16 32 128 256 512; do
  sips -z $n $n "$stage/icon.png" --out "$icons/icon_${n}x$n.png" >/dev/null
  sips -z $((n*2)) $((n*2)) "$stage/icon.png" --out "$icons/icon_${n}x$n@2x.png" >/dev/null
done
iconutil -c icns "$icons" -o "$res/AppIcon.icns"
# SIGN may name a Developer ID; without one the app is signed ad hoc and macOS asks before opening it.
codesign --force --options runtime --sign "${SIGN:--}" "$app"
codesign --verify --strict "$app"
# Fail if anything that looks like game data got in.
if find "$app" \( -iname '*.dll' -o -iname '*.ngn' -o -iname '*.raw' -o -iname '*.anm' -o -iname '*.sav' -o -iname '*.cfg' -o -iname '*.exe' -o -iname '*.bmp' -o -iname '*.wav' -o -iname '*.tga' -o -iname '*.iso' \) | grep .; then
  echo 'Game files in the package'; exit 1
fi
mkdir "$stage/disk"; ditto "$app" "$stage/disk/$name.app"; ln -s /Applications "$stage/disk/Applications"
hdiutil create -quiet -ov -volname "$name" -srcfolder "$stage/disk" -format UDZO "$out/Toy-Story-2-Mac.dmg"
rm -rf "${out:?}/${name:?}.app"; mv "$app" "$out/"; rm -rf "${stage:?}"
(cd "$out" && shasum -a 256 Toy-Story-2-Mac.dmg | tee Toy-Story-2-Mac.dmg.sha256; du -h Toy-Story-2-Mac.dmg)
