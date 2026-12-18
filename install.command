#!/bin/bash
# Installs Reference Lab into your user plug-in folders.
cd "$(dirname "$0")"
AU=~/Library/Audio/Plug-Ins/Components
VST=~/Library/Audio/Plug-Ins/VST3
mkdir -p "$AU" "$VST"
rm -rf "$AU/Reference Lab.component" "$VST/Reference Lab.vst3"
cp -R "Reference Lab.component" "$AU/"
cp -R "Reference Lab.vst3" "$VST/"
xattr -dr com.apple.quarantine "$AU/Reference Lab.component" "$VST/Reference Lab.vst3" 2>/dev/null
killall -9 AudioComponentRegistrar 2>/dev/null
echo ""
echo "Reference Lab is installed. Quit and reopen Ableton."
