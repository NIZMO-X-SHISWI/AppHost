# AppHost + FL Studio Link (experimental)

- **AppHost**: a VST3 plugin (Windows) that opens a desktop app inside your DAW.
- **fl_link.py**: a Blender add-on that syncs Blender with FL Studio (BPM, play position, level, bar ruler, markers).

## Install AppHost
1. Download **AppHost-VST3** from the Actions tab (GitHub account needed).
2. Copy the `AppHost.vst3` folder to `C:\Program Files\Common Files\VST3`
3. In FL Studio: Options > Manage plugins > Find installed plugins.

## Install the Blender add-on (Blender 4.2+)
1. Download `fl_link.py`.
2. Edit > Preferences > Add-ons > arrow menu > Install from Disk.

## Usage
1. Add AppHost to the **Master** mixer track.
2. Click **Browse**, choose Blender, then **Launch**.
3. In Blender press **N** and open the **FL** tab.
4. Press Play in FL Studio.
5. The **Marker** button adds a marker in Blender at the play position.

The custom property `fl_level` on the scene can drive animations.

## Limitations
- FL Studio markers are not imported automatically.
- Audio is not streamed to Blender, only its level.
- The bar ruler assumes a constant tempo.
- Microsoft Store or run-as-admin apps may not embed.

## بالعربية
ضع AppHost على قناة Master، واختر Blender ثم Launch، وفي Blender اضغط N وافتح تبويب FL.
