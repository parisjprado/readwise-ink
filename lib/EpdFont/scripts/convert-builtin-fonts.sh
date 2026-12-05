#!/bin/bash

set -e

cd "$(dirname "$0")"

PYTHON_BIN="${PYTHON:-python3}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"

READER_FONT_STYLES=("Regular" "Italic" "Bold" "BoldItalic")
READER_FONT_SIZES=(12 14 16 18)

running_jobs=0
run_throttled() {
  "$@" &
  running_jobs=$((running_jobs + 1))
  if [ "$running_jobs" -ge "$JOBS" ]; then
    wait -n
    running_jobs=$((running_jobs - 1))
  fi
}

gen_font() {
  local out="$1"
  shift
  "$PYTHON_BIN" "$@" > "$out"
  echo "Generated $out"
}

reader_font_path() {
  local family="$1"
  local style="$2"
  case "$family" in
    libron)     echo "../builtinFonts/source/Libron/Libron-${style}.ttf" ;;
    newsreader) echo "../builtinFonts/source/Newsreader/Newsreader-${style}.ttf" ;;
    atkinson)   echo "../builtinFonts/source/AtkinsonHyperlegibleNext/AtkinsonHyperlegibleNext-${style}.ttf" ;;
    inter)      echo "../builtinFonts/source/Inter/Inter-${style}.ttf" ;;
    *)          echo "Unknown family: $family" >&2; exit 1 ;;
  esac
}

for family in libron newsreader atkinson inter; do
  for size in "${READER_FONT_SIZES[@]}"; do
    for style in "${READER_FONT_STYLES[@]}"; do
      style_lower=$(echo "$style" | tr '[:upper:]' '[:lower:]')
      font_name="${family}_${size}_${style_lower}"
      font_path=$(reader_font_path "$family" "$style")
      output_path="../builtinFonts/${font_name}.h"
      run_throttled gen_font "$output_path" fontconvert.py "$font_name" "$size" "$font_path" \
        --2bit --compress --pnum --zopfli --force-autohint --latin-only --min-kern 12 --kern-quant 8
    done
  done
done

# Arabic glyphs for UI text (menus, file browser titles). The built-in fonts
# must cover the *output* of MiniBidi's do_shape() — contextual presentation
# forms — not base letters, or shaped UI text silently drops glyphs.
ARABIC_INTERVALS=(
  --additional-intervals 0x060C,0x060C
  --additional-intervals 0x061B,0x061B
  --additional-intervals 0x061F,0x061F
  --additional-intervals 0x0621,0x0621
  --additional-intervals 0x0640,0x0640
  --additional-intervals 0x0654,0x0654
  --additional-intervals 0x0660,0x0669
  --additional-intervals 0x06BA,0x06BA
  --additional-intervals 0x06D4,0x06D4
  --additional-intervals 0x06D5,0x06D5
  --additional-intervals 0x06F0,0x06F9
  --additional-intervals 0xFB56,0xFB59
  --additional-intervals 0xFB66,0xFB69
  --additional-intervals 0xFB7A,0xFB7D
  --additional-intervals 0xFB88,0xFB95
  --additional-intervals 0xFB9E,0xFB9F
  --additional-intervals 0xFBA6,0xFBB1
  --additional-intervals 0xFBFC,0xFBFF
  --additional-intervals 0xFE80,0xFEFC
)

# Default UI family: Libron (1-bit with multilingual Noto/Ubuntu fallbacks)
UI_FONT_SIZES=(10 12)
UI_FONT_STYLES=("Regular" "Bold")

for size in "${UI_FONT_SIZES[@]}"; do
  for style in "${UI_FONT_STYLES[@]}"; do
    style_lower=$(echo "$style" | tr '[:upper:]' '[:lower:]')
    font_name="libron_ui_${size}_${style_lower}"
    noto_style=$([ "$style" = "Bold" ] && echo ExtraBold || echo SemiBold)
    font_path="../builtinFonts/source/Libron/Libron-${style}.ttf"
    latin_fallback_path="../builtinFonts/source/NotoSans/NotoSans-${noto_style}.ttf"
    hebrew_path="../builtinFonts/source/NotoSansHebrew/NotoSansHebrew-${noto_style}.ttf"
    arabic_path="../builtinFonts/source/NotoSansArabic/NotoSansArabic-${noto_style}.ttf"
    viet_path="../builtinFonts/source/Ubuntu/Ubuntu-Vietnamese-${style}.ttf"
    output_path="../builtinFonts/${font_name}.h"
    run_throttled gen_font "$output_path" fontconvert.py "$font_name" "$size" \
      "$font_path" "$latin_fallback_path" "$hebrew_path" "$arabic_path" "$viet_path" \
      --additional-intervals 0x05D0,0x05EA "${ARABIC_INTERVALS[@]}" --min-kern 16 --kern-quant 8 --force-autohint
  done
done

run_throttled gen_font "../builtinFonts/libron_ui_8_regular.h" fontconvert.py libron_ui_8_regular 8 \
  ../builtinFonts/source/Libron/Libron-Regular.ttf \
  ../builtinFonts/source/NotoSans/NotoSans-SemiBold.ttf \
  ../builtinFonts/source/NotoSansHebrew/NotoSansHebrew-SemiBold.ttf \
  ../builtinFonts/source/NotoSansArabic/NotoSansArabic-SemiBold.ttf \
  ../builtinFonts/source/Ubuntu/Ubuntu-Vietnamese-Regular.ttf \
  --additional-intervals 0x05D0,0x05EA "${ARABIC_INTERVALS[@]}" \
  --glyph-x-nudge 0x31,16 --min-kern 16 --kern-quant 8 --force-autohint

# Selectable secondary built-in UI families (compact Latin-only 1-bit)
ui_font_path() {
  local family="$1"
  local style="$2"
  case "$family" in
    newsreader_ui)
      local w=$([ "$style" = "Bold" ] && echo UiExtraBold || echo UiSemiBold)
      echo "../builtinFonts/source/Newsreader/Newsreader-${w}.ttf" ;;
    atkinson_ui)
      local w=$([ "$style" = "Bold" ] && echo ExtraBold || echo SemiBold)
      echo "../builtinFonts/source/AtkinsonHyperlegibleNext/AtkinsonHyperlegibleNext-${w}.ttf" ;;
    inter_ui)
      local w=$([ "$style" = "Bold" ] && echo UiExtraBold || echo UiSemiBold)
      echo "../builtinFonts/source/Inter/Inter-${w}.ttf" ;;
    *)
      echo "Unknown UI family: $family" >&2; exit 1 ;;
  esac
}

for family in newsreader_ui atkinson_ui inter_ui; do
  for size in "${UI_FONT_SIZES[@]}"; do
    for style in "${UI_FONT_STYLES[@]}"; do
      style_lower=$(echo "$style" | tr '[:upper:]' '[:lower:]')
      font_name="${family}_${size}_${style_lower}"
      font_path=$(ui_font_path "$family" "$style")
      output_path="../builtinFonts/${font_name}.h"
      run_throttled gen_font "$output_path" fontconvert.py "$font_name" "$size" "$font_path" \
        --latin-only --min-kern 16 --kern-quant 8 --force-autohint
    done
  done
  font_name="${family}_8_regular"
  font_path=$(ui_font_path "$family" Regular)
  output_path="../builtinFonts/${font_name}.h"
  run_throttled gen_font "$output_path" fontconvert.py "$font_name" 8 "$font_path" \
    --latin-only --glyph-x-nudge 0x31,16 --min-kern 16 --kern-quant 8 --force-autohint
done

wait

echo ""
echo "Running compression verification..."
"$PYTHON_BIN" verify_compression.py ../builtinFonts/
