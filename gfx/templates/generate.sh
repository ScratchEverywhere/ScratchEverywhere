#!/bin/bash
set -e

#  /\___/\
# | + w o |
#  ‾‾‾‾‾‾‾
# Scratch Everywhere! asset generation script

command -v magick >/dev/null || { echo "ImageMagick is required."; exit 1; }
command -v pngquant >/dev/null || { echo "pngquant is required."; exit 1; }

ITCHY_PATH="itchy.svg"
BG_PATH="background.png"
LOGO_PATH="../menu/logo.svg"
OUTLINED_LOGO_PATH="../menu/logo.svg"
BW_LOGO_PATH="../playdate/src/logo.svg"
GENERATION_PATH="generated"
mkdir -p "$GENERATION_PATH"
CENTER_COLOR=$(magick "$BG_PATH" -gravity center -crop 1x1+0+0 +repage -format "%[pixel:p{0,0}]" info:)

echo "[ASSETS] Generating..."
# GENERATION RECIPES
# --- Icon ---
echo "[ASSETS]-> Icon"
magick \
    "$BG_PATH" \
    -gravity center \
    -resize 1024x1024! \
    -extent 1024x1024 \
    -blur 0x95 \
    \( -density 600 -background none "$ITCHY_PATH" \
       -resize 860x860 \) \
    -gravity center \
    -composite \
    "$GENERATION_PATH/icon.png"

# --- Wide Icon ---
echo "[ASSETS]-> Wide Icon"
magick \
    -size 1280x720 xc:"$CENTER_COLOR" \
    \( -density 600 -background none "$LOGO_PATH" \
       -resize 1100x600 \) \
    -gravity center \
    -geometry +0+40 \
    -composite \
    "$GENERATION_PATH/wide-icon.png"

# --- Banner ---
echo "[ASSETS]-> Banner"
magick \
    "$BG_PATH" \
    -resize 684x256^ \
    -gravity center \
    -blur 0x50 \
    -extent 684x256 \
    \
    \( -density 600 -background none "$ITCHY_PATH" \
       -resize x320 \) \
    -gravity west \
    -geometry -175+0 \
    -composite \
    \
    \( -density 600 -background none "$OUTLINED_LOGO_PATH" \
       -resize x220 \
    \) \
    -gravity east \
    -geometry +40+25 \
    -composite \
    "$GENERATION_PATH/banner.png"

# --- BG with center logo ---
echo "[ASSETS]-> BG with center logo"
magick \
    "$BG_PATH" \
    -resize 1920x1080^ \
    -gravity center \
    -extent 1920x1080 \
    \
    \( -density 600 -background none "$OUTLINED_LOGO_PATH" \
       -resize 720x720 \
    \) \
    -gravity center \
    -geometry +0+30 \
    -composite \
    "$GENERATION_PATH/background-logo.png"

# --- BG with left logo ---
echo "[ASSETS]-> BG with left logo"
magick \
    "$BG_PATH" \
    -resize 1280x720^ \
    -gravity center \
    -extent 1280x720 \
    \
    \( -density 600 -background none "$OUTLINED_LOGO_PATH" \
       -resize 512x512 \
    \) \
    -gravity west \
    -geometry +60+0 \
    -composite \
    "$GENERATION_PATH/background-logo-left.png"

echo "[ASSETS] Done!"

# _-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_-_

# PLATFORM CONVERSIONS
echo "[PLATFORMS] Generating..."

mkdir -p \
    ../psp \
    ../vita/livearea/contents \
    ../ps4 \
    ../linux \
    ../windows \
    ../playdate/launcher \
    ../wii \
    ../wiiu \
    ../ut \
    ../3ds

# --- PSP ---
echo "[PLATFORMS]-> PSP"

magick "$GENERATION_PATH/wide-icon.png" \
    -resize 144x80! \
    ../psp/ICON0.png

magick "$BG_PATH" \
    -resize 480x272^ \
    -gravity center \
    -extent 480x272 \
    ../psp/PIC1.png


# --- Vita ---
echo "[PLATFORMS]-> Vita"

magick "$GENERATION_PATH/icon.png" \
    -resize 128x128! PNG32:/tmp/vita-icon.png
pngquant --posterize 1 --force --output ../vita/icon0.png /tmp/vita-icon.png
rm -f /tmp/vita-icon.png

magick "$GENERATION_PATH/background-logo-left.png" \
    -resize 840x500^ \
    -gravity center \
    -extent 840x500 \
    PNG32:/tmp/vita-bg.png
pngquant --posterize 1 --force --output ../vita/livearea/contents/bg.png /tmp/vita-bg.png
rm -f /tmp/vita-bg.png


# --- PS4 ---
echo "[PLATFORMS]-> PS4"

magick "$GENERATION_PATH/icon.png" \
    -resize 512x512! \
    ../ps4/icon0.png

cp -f "$BG_PATH" ../ps4/pic0.png

cp -f "$GENERATION_PATH/background-logo.png" ../ps4/pic1.png


# --- Linux ---
echo "[PLATFORMS]-> Linux"

cp -f "$ITCHY_PATH" ../linux/scratch-everywhere.svg


# --- Windows ---
echo "[PLATFORMS]-> Windows"

magick "$GENERATION_PATH/icon.png" \
    -define icon:auto-resize=256,128,64,48,32,16 \
    ../windows/icon.ico


# --- Ubuntu Touch ---
echo "[PLATFORMS]-> Ubuntu Touch"

magick "$GENERATION_PATH/icon.png" \
    -resize 256x256! \
    ../ut/assets/logo.png


echo "[PLATFORMS]-> Playdate"

PD_CAT="-density 600 -background white $ITCHY_PATH -resize 1000x1000 -alpha remove -alpha off -colorspace Gray -threshold 85% -trim +repage"
PD_LOGO="-density 600 -background white $BW_LOGO_PATH -resize 1000x -alpha remove -alpha off -colorspace Gray -threshold 50% -trim +repage"

magick -size 32x32 xc:white +size \
    \( -density 600 -background white $ITCHY_PATH -resize 1000x1000 -alpha remove -alpha off -colorspace Gray -trim +repage -resize 30x30 -threshold 88% \) \
    -gravity center -compose darken -composite \
    -type bilevel ../playdate/launcher/icon.png

magick -size 350x155 xc:white +size \
    \( $PD_CAT -resize x105 -threshold 50% \) \
    -gravity west -geometry +16+0 -compose darken -composite \
    \( $PD_LOGO -resize 180x -threshold 50% \) \
    -gravity east -geometry +16+4 -compose darken -composite \
    -type bilevel ../playdate/launcher/card.png

magick -size 400x240 xc:white +size \
    \( $PD_CAT -resize x72 -threshold 50% \) \
    -gravity north -geometry +0+16 -compose darken -composite \
    \( $PD_LOGO -resize 250x -threshold 50% \) \
    -gravity south -geometry +0+20 -compose darken -composite \
    -type bilevel ../playdate/launcher/launchImage.png


# --- Wii ---
echo "[PLATFORMS]-> Wii"

magick "$GENERATION_PATH/banner.png" \
    -resize 128x48! \
    -background "$CENTER_COLOR" \
    -alpha remove \
    -alpha off \
    PNG32:/tmp/wii-icon.png

pngquant --posterize 1 --force --output ../wii/icon.png /tmp/wii-icon.png
rm -f /tmp/wii-icon.png


# --- Wii U ---
echo "[PLATFORMS]-> Wii U"

magick "$BG_PATH" \
    -resize 854x480^ \
    -gravity center \
    -extent 854x480 \
    ../wiiu/drc-splash.png

magick "$GENERATION_PATH/background-logo.png" \
    -resize 1280x720^ \
    -gravity center \
    -extent 1280x720 \
    ../wiiu/tv-splash.png

magick "$GENERATION_PATH/icon.png" \
    -resize 128x128! \
    ../wiiu/icon.png

magick "$GENERATION_PATH/banner.png" \
    -resize 256x96! \
    ../wiiu/hbl-icon.png

magick "$GENERATION_PATH/icon.png" \
    -resize 256x256! \
    -quality 95 \
    ../switch/icon.jpg


# --- 3DS ---
echo "[PLATFORMS]-> 3DS"

magick \
    -size 256x128 xc:none \
    \( -density 600 -background none "$LOGO_PATH" \
        -resize x115 \
    \) \
    -gravity center \
    -geometry +0+10 \
    -composite \
    -channel A \
    -threshold 50% \
    +channel \
    ../3ds/banner.png

magick "$GENERATION_PATH/icon.png" \
    -resize 48x48! \
    ../icon.png


# --- macOS ---
echo "[PLATFORMS]-> macOS"

ICONSET_DIR="/tmp/ScratchEverywhere.iconset"
rm -rf "$ICONSET_DIR"
mkdir -p "$ICONSET_DIR"

for base in 16 32 128 256 512; do
    double=$((base * 2))
    magick "$GENERATION_PATH/icon.png" \
        -resize "${base}x${base}!" \
        PNG32:"$ICONSET_DIR/icon_${base}x${base}.png"
    magick "$GENERATION_PATH/icon.png" \
        -resize "${double}x${double}!" \
        PNG32:"$ICONSET_DIR/icon_${base}x${base}@2x.png"
done

if command -v iconutil >/dev/null 2>&1; then
    iconutil -c icns "$ICONSET_DIR" -o ../macOS/Icon.icns
else
	# Small little python thingy to construct icns file format.
    python3 - "$ICONSET_DIR" ../macOS/Icon.icns <<'PY'
import struct, sys
src, out = sys.argv[1:3]
chunks = [
    ("ic11", "icon_16x16@2x.png"), ("ic12", "icon_32x32@2x.png"),
    ("ic07", "icon_128x128.png"), ("ic13", "icon_128x128@2x.png"),
    ("ic08", "icon_256x256.png"), ("ic14", "icon_256x256@2x.png"),
    ("ic09", "icon_512x512.png"), ("ic10", "icon_512x512@2x.png"),
]
body = b""
for tag, name in chunks:
    data = open(f"{src}/{name}", "rb").read()
    body += tag.encode() + struct.pack(">I", len(data) + 8) + data
open(out, "wb").write(b"icns" + struct.pack(">I", len(body) + 8) + body)
PY
fi

rm -rf "$ICONSET_DIR"


echo "[PLATFORMS] Done!"
