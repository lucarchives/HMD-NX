# How Many Dudes NX

**Port homebrew hors ligne de How Many Dudes pour Nintendo Switch 1, version 0.1 (premier essai console).** Le NRO charge le moteur GameMaker de l'APK Android 100.1.78 (`libyoyo.so`, compilé YYC en ARM64). Il lui fournit un environnement Android simulé : JNI, Java de `RunnerJNILib`, EGL, AudioTrack et fichiers. La méthode et le chargeur viennent de [Gambonanza NX](../Gambonanza-NX/README.md).

> **Important : ce dépôt ne contient aucun fichier du jeu.** Chaque utilisateur doit fournir **sa propre copie de How Many Dudes (APK Android 100.1.78), obtenue légalement**. Ne demandez pas et ne partagez pas l'APK ni les données du jeu.

**État :** compilé et testé sur Mac (couche JNI, mémoire, signaux, looper), **pas encore lancé sur console**. Voir [REPRISE.md](REPRISE.md).

| Emplacement | Contenu |
|---|---|
| `projet/source/gm_*.c` | Nouveau pour GameMaker : hôte du runner (`gm_host.c`), JNI (`gm_jni.c`), Java simulé (`gm_java.c`), AudioTrack vers audout (`gm_audio.c`) |
| `projet/source/yoyo_imports.c` | Les 62 imports libc de libyoyo absents des bibliothèques Unity |
| `projet/source/` (le reste) | Repris de Gambonanza : chargeur ELF, libc bionic, threads, fichiers, diagnostic |
| `projet/tools/make_bindings.py` | Plan de liaison de libyoyo.so (101 140 emplacements, 0 en attente) |
| `projet/results/` | Rapports de liaison, régénérés par `make_bindings.py` |
| `validation/` | Préparation de la carte SD, tests hôte (dont `test_jni.c`) |
| `archives/unity/` | Couche Unity de Gambonanza retirée de la compilation (référence) |
| `sortie/sd/` | Arborescence à copier à la racine de la carte SD (générée, contient l'APK : ne pas publier) |

Le module de protection Play (`libpairipcore.so`) n'est ni chargé ni contourné. La vérification de licence du jeu (extension `bs_ownership_verification_android`) n'est pas simulée : comme toutes les extensions Java, elle reçoit `null`, comme sur un appareil où l'extension serait absente.
