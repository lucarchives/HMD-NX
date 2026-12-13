# Démarche du portage et installation

## Ce que contient l'APK

How Many Dudes (Butterscotch Shenanigans, `com.bscotch.hmd`, version 100.1.78) est un jeu **GameMaker** compilé en **YYC** : le code GML est traduit en C++ puis compilé en ARM64 dans `lib/arm64-v8a/libyoyo.so` (55 Mo, environ 20 000 fonctions `gml_Script_*`). Les données sont dans `assets/game.droid` (181 Mo, sprites, sons, salles) et la musique dans des `.ogg`. Ces entrées sont **stockées sans compression** dans l'APK, et le runner les y lit lui-même (libzip interne). Il n'y a donc rien à extraire.

`libpairipcore.so`, `libstub.so` et `libAPKVISION.so` sont chargées par la partie Java Android. Le runner ne les utilise pas, et le port les ignore.

## Ce qui change par rapport à Gambonanza

| Sujet | Gambonanza (Unity) | How Many Dudes (GameMaker) |
|---|---|---|
| Bibliothèques chargées | 6 (libmain, libunity, libil2cpp…) | 1 : `libyoyo.so` |
| Imports à lier | ~650 | 325 noms, 101 140 emplacements, tous résolus |
| Ramasse-miettes | Boehm, signaux émulés | Celui de GameMaker, sans signaux |
| Boucle d'images | ALooper et Choreographer | Le port appelle `RunnerJNILib.Process` à chaque image |
| Java | Unity Player, 236 entrées | `RunnerJNILib` : ~40 natives, ~70 méthodes Java |
| Son | AAudio | `android.media.AudioTrack` (OpenAL Soft), envoyé sur audout |
| Extensions | Aucune | 8 extensions Java, toutes absentes (réponse `null`) |

## Comment le runner est lancé

L'ordre vient du `classes.dex` de l'APK (`DemoGLSurfaceView`, `DemoRenderer.onSurfaceCreated`, `DemoRenderer.onDrawFrame`), lu avec un petit désassembleur Dalvik :

1. `JNI_OnLoad`, puis `initGLFuncs(1)` une fois le contexte EGL (Mesa, 1280 × 720, stencil 8 bits) créé.
2. `SetKeyValue` : 0 tablette, 1 dossier cache, 2 langue, 3 et 4 DPI, 5 version Android, 8 pays. La langue et le pays suivent la console.
3. `Startup("/switch/hmd/game.apk", "/switch/hmd/files/", "com.bscotch.hmd", 0, false)`.
4. À chaque image : écran tactile → `TouchEvent`, manette → `onGPKeyDown/Up`, `onGPNativeAxis`, `onGPNativeHat`, puis `Process(1280, 720, 0, 0, 0, 0, 0, 60)` et `eglSwapBuffers`. Si `Process` renvoie 0, le jeu se termine.

La manette est annoncée comme une « Nintendo Switch Pro Controller » (vendeur 057e, produit 2009). Ses boutons suivent leur étiquette : A valide, B annule.

## Installer le jeu

Il faut une **Switch 1 avec un firmware personnalisé** (Atmosphère) et le menu homebrew.

1. Préparer la carte avec **son propre APK**, acheté légalement (How Many Dudes 100.1.78, arm64) :
   ```sh
   DEVKITPRO=/opt/devkitpro sh validation/preparer-essai.sh /chemin/vers/HMD.apk
   ```
2. Copier le contenu de `sortie/sd/` à la racine de la carte SD :
   ```
   sdmc:/switch/hmd/hmd.nro
   sdmc:/switch/hmd/game.apk
   ```
3. Lancer **en mode application** : maintenir **R** en ouvrant un jeu installé, puis choisir « How Many Dudes NX ».
4. Récupérer `sdmc:/switch/hmd/boot.log` après chaque essai. Un fichier vide `sdmc:/switch/hmd/debug` active le journal détaillé.

Pour quitter : HOME, ou **+ et −** ensemble.
