#!/bin/sh
# Prépare un essai console : contrôle de l'APK, régénération du plan de
# liaison de libyoyo.so, compilation du NRO et dossier SD.
# Usage : sh validation/preparer-essai.sh /chemin/vers/HMD.apk
set -eu
root=$(CDPATH= cd -- "$(dirname "$0")/.." && pwd)
apk=${1:?Usage: $0 /chemin/vers/HMD.apk}
attendu=05c8aaba75f3cae5d563d022ac8cae475839444050165f15f43c04a723a6ddca
: "${DEVKITPRO:?Définir DEVKITPRO vers la racine de devkitPro}"
export DEVKITA64="${DEVKITA64:-$DEVKITPRO/devkitA64}"
export PATH="$DEVKITA64/bin:$DEVKITPRO/tools/bin:$PATH"

recu=$(shasum -a 256 "$apk" | cut -d' ' -f1)
[ "$recu" = "$attendu" ] || { echo "APK inattendu : $recu (attendu How Many Dudes 100.1.78 $attendu)" >&2; exit 1; }

cd "$root/projet"
python3 tools/make_bindings.py "$apk" --readelf "$DEVKITA64/bin/aarch64-none-elf-readelf"
python3 - <<'PY'
import json
r=json.load(open("results/bindings.json"))
reste={m:v["still_pending"] for m,v in r.items() if v["still_pending"]}
print("Imports encore en attente :", json.dumps(reste, indent=1) if reste else "aucun")
PY
make -j4

# Le runner GameMaker lit game.droid et la musique directement dans l'APK
# (entrées non compressées) : rien à extraire.
sd="$root/sortie/sd/switch/hmd"
mkdir -p "$sd"
cp hmd.nro "$sd/"
cp "$apk" "$sd/game.apk"
echo "Copier le contenu de $root/sortie/sd à la racine de la carte SD, lancer en mode application, puis récupérer switch/hmd/boot.log."
