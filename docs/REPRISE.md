# État technique et priorités

## Version 0.1 : prête pour un premier essai console

| Sujet | État |
|---|---|
| Liaison | 101 140 emplacements de libyoyo liés, 0 en attente (`results/bindings.json`). |
| Compilation | NRO sans avertissement (`-Werror`). |
| Tests hôte | `test_jni` (indices JNI, arguments, objets), mémoire, POSIX, looper et signaux : tous réussis sur Mac. |
| Console | **Pas encore essayé.** |

## Ce que le premier `boot.log` doit montrer, dans l'ordre

1. `ENTRY_CRC_OK lib/arm64-v8a/libyoyo.so`, `GROUP_BIND_COMPLETE`, puis `MODULE_MAPPED libyoyo.so` et `MODULE_INIT_DONE`.
2. `RUNNER_MAPPED`, `JNI_TABLE … missing=0`, `RUNNER_JNI_ONLOAD`.
3. `EGL_READY`, `RUNNER_INIT_GL`, `RUNNER_KEYS`, `RUNNER_STARTUP_ENTER`.
4. Les `JNI_CLASS`, `JAVA_FIELD`, `JAVA_UNHANDLED` et `EXTENSION_CALL` : ce que le runner demande encore à Java.
5. `RUNNER_PROCESS_RETURN n=1..3`, puis `BOOT_MS stage=first_frame`.

## Version 0.2.0 (textures ASTC, manette)

Essai 0.1.2 : le jeu démarre et une partie se lance, mais presque rien ne s'affiche. 31 des 34 pages de texture sont en ASTC 6×6. Mesa (nouveau) n'annonce pas `GL_KHR_texture_compression_astc_ldr`, donc le runner refusait de les créer. La manette était déclarée avec un masque de boutons vide (`buttonMask 00007800`), et seuls la croix et les sticks étaient associés.

- `astc.c` : décodeur ASTC LDR 2D (toutes tailles de bloc jusqu'à 12×12) et encodeur DXT5 rapide. Validé sur Mac sur les pages du jeu : aucun bloc en erreur, images nettes. Aller-retour ASTC→DXT5 entre 37 et 46 dB.
- `gm_gl.c` : `glGetString(GL_EXTENSIONS)` ajoute l'extension ASTC. Le premier `glCompressedTexImage2D` ASTC est d'abord envoyé tel quel au pilote (`GL_ASTC_PROBE … -> hardware|software+DXT5`). S'il le refuse, chaque page est décodée par bandes de 12 lignes puis réencodée en DXT5 (16 Mo par page 4096², contre 64 Mo en RGBA). Branché par `gDlSym(libGLESv2)` et par l'adaptateur `eglGetProcAddress` → `gmEglGetProcAddress`. `GLSupportsASTC` répond 1.
- À lire dans le journal : `GL_ASTC_EXTENSION`, `GL_ASTC_PROBE`, `GL_ASTC_SOFT … ms total_mb=`. La durée par page sur console n'est pas encore mesurée (0,25 s sur Mac).
- Manette : masque 0x7FF (A B X Y Select Home Start, clics des sticks, L R). ZL/ZR restent les axes 4 et 5. Le jeu gère la manette (`HMDInputRebinding`, `init_gamepad`).

## Version 0.3.0 (manette, sortie propre, fps)

Essai 0.2.0, 50 min de jeu : les textures passent par le GPU (`GL_ASTC_PROBE … -> hardware`, aucun décodage logiciel). Il restait des chutes de fps, la manette sans effet et un doute sur la sauvegarde. Le journal se tait après la 3e image, et quitter par HOME tuait le processus, donc rien sur la partie elle-même.

- **Manette.** L'association des boutons est maintenant correcte (`Found Mapping`). Mais le jeu a sa propre extension Java `com.bscotch.hmd.AndroidInputs`, qui démarre en mode « touch ». Elle passe en mode « mouse » au premier mouvement d'une manette ou d'une souris (`onGenericMotionEvent`), et en mode « touch » au toucher. À chaque bascule elle envoie un évènement Async Social 70 `{type: android_input_detected, input_type}`. Sans elle, le jeu restait en mode tactile. `gm_host.c` l'émule (`set_main_input`, natives `jCreateDsMap`, `DsMapAddString`, `CreateAsynEventWithDSMap`), et `android_main_input_is_touch` répond l'état courant.
- **Sauvegarde.** Le jeu sauvegarde de façon asynchrone dans `files/Game/` et `files/Backup/Game/`. La partie de l'essai (semaine 66) y est bien. Copie dans `sortie/sauvegardes/2026-12-08/` (non publiée). La sortie est maintenant verrouillée (`appletLockExit`) : fermer le logiciel depuis HOME envoie un message au lieu de tuer le processus. `Pause(0)` est appelé quand on quitte ou perd le focus, `Resume(0)` au retour, puis 0,8 s d'attente pour laisser les écritures finir.
- **Fps.** Le jeu tourne en YYC sur un seul fil, avec le CPU à 1020 MHz. Pendant le jeu, le CPU passe à 1785 MHz (fréquence du mode boost du système) via clkrst. Il revient à 1020 MHz à la sortie. Un fichier `switch/hmd/no-overclock` désactive ce réglage. Des mesures par tranche de 10 s sont gardées en mémoire et écrites à la sortie : lignes `PERF t= fps= process_avg= swap_avg= over20ms=`. Si `process` domine, la logique du jeu est la limite ; si c'est `swap`, c'est le GPU.
- Icône : `projet/icon.jpg` (couverture fournie par l'utilisateur, non publiée).

## Version 0.4.0

Essai 0.3.0 : la sauvegarde est retrouvée au lancement, mais les Joy-Con n'ont toujours aucun effet, et l'écran reste noir environ 18 s au démarrage.

- **Manette.** Le runner appelle `EnumerateGamepadDevices` à chaque changement de mode d'entrée, et le port déclarait la manette à chaque fois. Le jeu en voyait jusqu'à 20 (`gamepadcount to 20`). Elle n'est plus déclarée qu'une fois, comme le fait `PollInputDevices` sur Android. `INPUT_MODE` bascule bien entre touch et mouse.
- **Écran noir.** Startup lit game.droid en 11,5 s (16 Mo/s), par petits `fread`, avec le tampon de 1 Ko de newlib. L'APK est maintenant ouvert avec un tampon de 1 Mo (`FILE_APK_OPEN`). De plus, `gm_splash` (gm_gl.c) affiche, comme l'activité Android, `assets/splash.png` lu dans l'APK de l'utilisateur (PNG décodé par `gm_png_rgba`, recadré pour couvrir l'écran) dès que le contexte GL existe, environ 2,6 s après le lancement. L'écran de chargement du jeu, avec le logo, prend le relais ensuite.
- PERF 0.3.0 : 59 fps quand rien ne charge (`process_avg` 16,8 ms) ; les pointes viennent de `process` (chargements de 0,3 à 5 s), pas de l'affichage (`swap` < 0,5 ms). Le CPU est bien à 1785 MHz.

## Version 0.4.1 (diagnostic manette)

Essai 0.4.0 : une seule manette, `INPUT_MODE` bascule bien, mais le jeu ne réagit toujours pas. Le tampon de 1 Mo n'a rien changé : game.droid prend toujours 13 s. Le splash de l'APK s'affiche bien.

- Le jeu traite `gamepad discovered` dans `gml_Object_o_input_Other_75` (yoyo+0x110ee88). Ce code teste "Joy-Con", "Handheld", "Pro Controller", et son message « Found a viable gamepad » vient de `xbox_request_user_account`. Les `show_debug_message` du jeu ne sortent pas dans cette version.
- `gm_trace.c` redirige le GOT de `YYGML_CallLegacyFunction` (JUMP_SLOT yoyo+0x2e0e1f8). Il journalise les appels `gamepad_*` et `os_*`, et tout ce qu'appelle le gestionnaire `gamepad discovered`, avec les arguments et le résultat : lignes `GML …`, 1500 au plus. Les noms viennent de la table `the_functions`. `PAD_KEY_DOWN` confirme les appuis envoyés.

## Version 0.4.2 (diagnostic manette, suite)

Essai 0.4.1 : rien n'a été tracé. La table `the_functions` était encore vide à l'installation (`numb=0`), et aucun appel n'est venu du gestionnaire `gamepad discovered`. Les noms sont maintenant résolus au premier appel. `GML_TRACE calls=` à la sortie confirme que le crochet tourne. `GMGamePad::SetConnected` (GOT yoyo+0x2e25e68, c'est lui qui poste `gamepad discovered`) et `GamePadRestart` (yoyo+0x2e25e70) sont aussi tracés.

## Version 0.4.3 (manette : branche Switch du jeu)

- Cause trouvée : le gestionnaire « gamepad discovered » du jeu (gml_Object_o_input_Other_75) commence par `if (!on_switch()) return;`. Sur Android, le jeu n'enregistre donc jamais de manette.
- gm_trace.c détourne le slot GOT de gml_Script_on_switch (yoyo+0x2e0e268). La réponse vaut true seulement quand l'appelant est o_input_Other_75, o_input_Step_1, joycon_is_split, setup_gamepad_key_displays, bs_set_gamepad_sprites ou check_show_gamepad. Les sauvegardes, le code en ligne et le reste voient toujours Android.
- La manette s'annonce sous le nom « Pro Controller », celui qu'utilise le runner Switch et que le jeu compare.
- Si o_input tourne sans que le gestionnaire ait vu la manette, celle-ci est réannoncée une fois (GAMEPAD_REANNOUNCE).
- Fluidité : libnx démarre chaque pthread sur le cœur 0 et l'y laisse, si bien que le thread de jeu, le mixage audio et les threads de chargement se partageaient un seul cœur. nx_cores.c (via `-Wl,--wrap=pthread_create`) envoie chaque nouveau thread sur les cœurs 1-2, et le thread de jeu se fixe seul sur le cœur 0. Un fichier `switch/hmd/one-core` désactive cette répartition. À vérifier dans boot.log : lignes `THREAD_CORE`.
- La trace GML filtre désormais avec une table d'un octet par fonction, au plus 8 lignes par fonction et par type de résultat, 600 lignes au total : chaque écriture sur la SD bloque une image.
- Lignes à chercher dans boot.log : `ON_SWITCH true for ...`, puis des appels `GML gamepad_button_check` / `gamepad_is_connected`.

## Version 0.4.4 (tactile rétabli, garde-fous manette)

- Essai 0.4.3 : le jeu a enregistré la manette (« New Gamepad [0] - Pro Controller », ACTIVE_GAMEPADS rempli), mais ni les Joy-Con ni le tactile ne répondaient. gamepad_hotkey_pressed interrogeait le bouton -1 (raccourci non associé).
- La branche Switch de o_input_Step_1 (tableau `gamepad` par canal d'entrée, JOYCON_MODES, resolution_set) est le suspect pour la perte du tactile.
- on_switch répond désormais true à o_input_Other_75 (enregistrement de la manette) en permanence, et aux autres scripts d'entrée seulement quand le dernier appareil utilisé est la manette. Un toucher repasse aussitôt sur le chemin Android, celui de la 0.4.2 où le tactile marchait.
- Fichier `switch/hmd/no-gamepad` : aucune manette annoncée et pas de détour d'on_switch, soit exactement le comportement de la 0.4.2.
- Trace : les appels gamepad_button_check* avec un vrai bouton (≥0) sont journalisés même quand leur résultat est faux, pour voir les associations bouton/action du jeu.
- Piste suivante pour les boutons : set_hotkeys_to_default (raccourcis `gamepad` / `gamepad_default`), init_gamepad / get_gpconfig_button (GAMEPAD_STYLE, GAMEPAD_KEY_REMAPS).

## Version 0.4.5 (mode souris, comme en 0.2.0)

- Essai 0.4.4 : ni tactile ni manette. Pourtant le runner reçoit tout : `device_mouse_check_button(0) -> 1` pendant les touchers, `gamepad_axis_value` suit le stick. C'est le jeu qui ignore ces entrées.
- Différence avec l'essai 0.2.0 (50 min joués au tactile) : `AndroidInputs.android_main_input_is_touch` y répondait null, donc le jeu tournait en mode « mouse » et prenait les touchers pour des clics. Depuis la 0.3.0, le port répondait 1 (mode « touch ») et envoyait des évènements 70.
- L'extension répond de nouveau null, et aucun évènement 70 n'est envoyé. Le dernier appareil utilisé (`INPUT_LAST touch|controller`) reste suivi dans gm_host.c : il décide si le code manette du jeu voit une Switch (gm_trace.c ; o_input_Other_75 la voit toujours).
- Si la manette ne réagit toujours pas : le jeu lit les boutons via `get_gamepad_button_held/press/release` (contrôlés par `GAMEPAD_ACTIVE`, écrit par init_gamepad) et via les raccourcis (`InputHandler` : `gamepad`/`gamepad_default`). Dans les traces 0.4.3/0.4.4, seuls des `gamepad_button_check*(0,-1)` apparaissent.

## Version 0.4.6 (mode sans échec)

- Essai 0.4.5 : toujours ni tactile ni manette. Le runner tourne (images, appuis `PAD_KEY_DOWN`), mais aucun ancien NRO n'est conservé pour comparer.
- Fichier `switch/hmd/safe-mode` : coupe tout ce qui a été ajouté depuis la 0.2.0 (splash, répartition des threads, hooks GOT de gm_trace.c, annonce de la manette, verrou HOME et hook de focus, horloge CPU). Le fichier est posé sur la carte pour l'essai. Sans verrou, fermer par HOME tue le processus : il faut quitter avec + et - ensemble.
- Sauvegarde copiée avant l'essai dans `sortie/sauvegardes/2026-12-08b/` (non publiée).
- Si le tactile marche en safe-mode, réactiver une à une les briques (no-gamepad, one-core, etc.) pour trouver laquelle bloque.

## Version 0.4.7 (manette branchée à l'usage)

- Essai 0.4.6 en safe-mode : le tactile fonctionne. Un appui Joy-Con fait planter le jeu (`CRASH pc=yoyo+0x17716e8 far=0x58`), parce que des touches étaient envoyées pour une manette jamais déclarée. C'est un défaut du safe-mode : pump_pad ne fait plus rien quand la manette est désactivée.
- Hypothèse : le jeu ignore le tactile tant qu'une manette est enregistrée.
- La manette est donc « branchée » au premier appui ou mouvement de stick (`onGPDeviceAdded`, ligne `GAMEPAD_ADDED`) et « débranchée » au premier toucher (`onGPDeviceRemoved`, ligne `GAMEPAD_REMOVED`). Le jeu reçoit ainsi gamepad discovered / gamepad lost et revient à son état tactile seul.
- EnumerateGamepadDevices ne fait plus rien. La réannonce de la 0.4.3 est retirée.
- Si le tactile ne marche pas dès le démarrage, avant tout appui Joy-Con, la cause est ailleurs : bisecter avec one-core, no-overclock, etc.

## Version 0.4.8 (même emplacement de manette, diagnostic navigation)

- Essai 0.4.7 : le tactile marche, et les Joy-Con « répondent » sans permettre une navigation normale. Chaque retrait/ajout créait un nouvel emplacement (pads 0 à 6).
- gm_trace.c `gm_trace_pad_plug` : après le premier ajout, toucher appelle `SetConnected(pad,0)` (le jeu reçoit « gamepad lost »), et la manette appelle `SetConnected(pad,1)` (« gamepad discovered »), toujours sur le même pad. Le hook bloque les reconnexions du runner tant que la manette est « débranchée ». Lignes `GAMEPAD_PLUG on/off`.
- Diagnostic : en mode manette, chaque appelant d'on_switch est noté une fois (`ON_SWITCH asked from=`).
- Constats statiques : l'évènement 70 (`android_input_detected`) est traité par `o_cakeframes_Other_70`, qui règle `cakeframe_intended_input_mode` mouse/touch. `check_show_gamepad` lit les boutons (gamepad_button_check_pressed sur une série de constantes) pour régler `GAMEPAD_ACTIVE`, mais on ne le voit jamais appelé dans les traces. `InputHandler` : gamepad/gamepad_default = argument 4 du constructeur.

## Version 0.4.9 (boutons traduits en touches clavier)

- Retour de l'utilisateur sur 0.4.7 : le stick gauche et la croix déplacent la sélection de case en case (la navigation au focus du jeu marche). Le stick droit bouge un curseur invisible. Les boutons n'ont aucun effet : les actions du jeu n'ont pas de bouton manette sur Android (`gamepad_button_check(pad,-1)`).
- Chaque bouton est aussi envoyé comme touche Android via `RunnerJNILib.KeyEvent(type, keycode, unicode, 0x101, 0)` : A→Entrée (66), B→Échap (111), X→Espace (62), Y→Tab (61), +→Échap. Lignes `PAD_AS_KEY`. Les touches tenues sont relâchées quand la manette est débranchée.
- À confirmer : quelles touches le jeu associe vraiment à ses actions (InputHandler, argument clavier). Adapter la table `button_keys` de gm_host.c selon l'essai.

## Version 0.4.10 (relevé des actions du jeu)

- Essai 0.4.9 : le tactile marche. La manette garde le même emplacement (pad 0) à chaque branchement. Dans le menu principal, impossible de naviguer ; dans la collection, le stick gauche navigue. A/B/X/Y n'ont aucun effet, même traduits en touches Android (`PAD_AS_KEY` envoyé, sans réaction du jeu).
- En mode manette, on_switch est demandé par on_console (yoyo+0x251c2f8), o_input_Step_1, bs_set_gamepad_sprites, o_async_manager_Step_0 (sauvegardes, non touché) et o_input_Other_75.
- gm_trace.c redirige les JUMP_SLOT de hmd_input_create (0x2e11700) et input_create (0x2e11910). Chaque définition d'action est journalisée (`INPUT_DEF`, 160 au plus), tableaux compris, lus via les built-ins du runner F_ArrayLength1D (0x17e9778) et F_ArrayGet (0x17e9860). Le but : connaître les touches et boutons de chaque action.

## Version 0.5.0 (boutons Joy-Con associés aux actions du jeu)

- Relevé 0.4.10 : 16 actions, toutes créées par `input_create(name, display, group, keyboard, gamepad, ...)` avec gamepad `undefined` (argument 4, InputHandler gamepad/gamepad_default). Touches clavier : back Échap(27), gameplay_pause Espace(32), speed Q/W/E, objets c_* 1 à 6. cursor_press et ui_* n'ont rien.
- gm_trace.c remplace l'argument 4 sur une copie de la liste d'arguments (l'undefined peut être g_undefinedRV, partagé). Associations : cursor_press A, back B, gameplay_pause +, speed_slow L, speed_normal Y, speed_fast R, c_dude_juice X, c_healthpot ZL, c_spores ZR, c_phone −, c_lightning clic stick gauche, c_meteor clic stick droit, ui_up/down/left/right croix. Lignes `INPUT_BIND`.
- La traduction en touches clavier (0.4.9) est retirée : sans effet, et elle aurait doublé les actions.
- + et − ensemble quittent toujours le jeu (boucle gm_host.c).

## Version 0.5.1 (la croix pilote le stick gauche)

- Essai 0.5.0 : A permet de naviguer dans le menu principal, et L/Y/R changent bien la vitesse en partie. En partie, le stick gauche agit comme un curseur. Dans la collection, seul le stick gauche navigue (case par case). La croix ne fait rien, alors que le runner la reçoit (`gamepad_button_check_pressed(0,32781) -> 1`) : les menus suivent l'axe du stick gauche, pas les actions ui_*.
- Quand le stick gauche est au repos, la croix envoie aussi les axes 0/1 du stick (gm_host.c pump_pad). Les actions ui_* restent sans bouton, pour éviter un double pas.

## Version 0.5.2 (GAMEPAD_ACTIVE : curseur visible, défilement)

- Demandes de l'utilisateur : faire défiler la collection, afficher le curseur en partie, et si possible une commande qui saute de case cliquable en case cliquable.
- `check_show_gamepad` allume GAMEPAD_ACTIVE quand la manette est utilisée et l'éteint sur un clic ou un toucher. GAMEPAD_ACTIVE commande la visibilité du curseur (`cursor_get_visible`) et le défilement qui suit la sélection (`ui_navigate_autoscroll`). Son seul appelant est le Step d'o_xbox_gamepad_init, objet jamais créé sur Android. Le JUMP_SLOT 0x2e0f248 est appelé par le stub PLT 0x2cf96e0.
- **Attention :** les noms de PLT d'objdump sont décalés d'une entrée pour libyoyo. Vérifier le slot du stub (`ldr x17,[x16,#off]`) avant de croire un `CALL` d'annot.py.
- gm_trace.c appelle `check_show_gamepad(undefined)` (0x21c5304) depuis le hook on_switch, quand l'appelant est o_input_Step_1 (retour 0x110d4fc). L'appel a lieu en mode manette et pendant 10 images après un toucher. Lignes `CHECK_SHOW_GAMEPAD`.
- Défilement de repli possible si besoin : `RunnerJNILib.MouseWheelEvent(float)` ajoute le delta à la molette (scroll_check lit mouse_wheel_up/down et le point du curseur).

## Version 0.5.3 (retour à la 0.5.1, gâchettes corrigées)

- Essai 0.5.2 : pire que la 0.5.0. Plus de navigation au menu ni dans la collection, et pas de curseur. Appeler check_show_gamepad retirait aussi le pad d'ACTIVE_GAMEPADS (`gamepad_is_connected(0) -> 0` après un toucher) et dérangeait la navigation. L'appel est coupé.
- ZL/ZR : au repos, les axes 4/5 valaient -1, que le runner lit comme gâchette appuyée (`gamepad_button_check(0,32775) -> 1` en permanence). Ils valent maintenant 0 au repos et 1 appuyés.
- La 0.5.1 (croix sur le stick gauche) n'avait pas été testée seule : cette version la contient.
- Restent ouverts : le curseur visible en partie, le défilement de la collection, et une navigation qui saute de case cliquable en case cliquable.

## Version 0.6.0 (pointeur manette)

- Essai 0.5.3 : en partie, le stick gauche sert de curseur (ça convient à l'utilisateur), mais ce curseur n'est jamais dessiné. Dans la collection, impossible de naviguer sans le tactile.
- Le port dessine maintenant son propre pointeur (gm_gl.c `gm_cursor_draw`, juste avant le swap). C'est un disque blanc cerclé de sombre. Chaque état GL touché est relu puis restauré, et le programme est créé une fois (`CURSOR_GL`).
- Commandes (gm_host.c `pump_pointer`) :
  - Stick gauche et croix : déplacent le pointeur.
  - A : touche sous le pointeur. A tenu en bougeant fait un glissé. Le doigt virtuel est le dernier slot tactile (9), et les vrais doigts n'utilisent que 0 à 8.
  - Stick droit : molette (`RunnerJNILib.MouseWheelEvent`, ±1 par cran, toutes les 3 à 12 images selon la poussée). La souris du runner suit le pointeur (`MouseMoveEvent`), car les listes testent la molette sous la souris.
  - Les autres boutons (B, X, Y, L, R, ZL, ZR, +, −, clics de stick) restent des boutons de manette. La manette est branchée quand l'un d'eux est pressé et débranchée par A ou un toucher.
  - Les sticks ne sont plus envoyés comme axes ; seules les gâchettes le sont.
- Un vrai toucher cache le pointeur.

## Version 0.6.1 (A = doigt 0)

- Essai 0.6.0 : le stick droit fait défiler la collection. A ne fait rien, car le doigt virtuel était sur le slot 9, alors que le jeu ne lit que le doigt 0 (`device_mouse_check_button(0,…)`). Le pointeur est maintenant le doigt 0, et un vrai doigt le relâche d'abord (`pointer_release`). Le boot.log 0.6.0 n'a pas été relu, la carte SD n'étant pas montée.

## Points à surveiller

- **Licence.** `EXTENSION_CALL BSOwnershipVerificationAndroid.…` montrera ce que le jeu demande, et la suite du journal ce qu'il fait d'une réponse `null`. Le port ne fabrique pas de réponse « Licensed ». Si le jeu bloque sur ce point, c'est une limite du projet.
- **Son.** OpenSL ES n'est pas fourni : le `dlopen("libOpenSLES.so")` du runner échoue (`DLOPEN_FAIL`), et il devrait alors se rabattre sur AudioTrack (`AUDIOTRACK_NEW`, `AUDOUT_START`). C'est une hypothèse, pas encore vérifiée. Si le runner exige OpenSL ES, il faudra l'écrire.
- **Mémoire.** L'APK fait 330 Mo et game.droid 181 Mo. Les pages de texture vont jusqu'à 2048 × 4096. Le jeu doit tourner en mode application.
- **Process ≠ 0 ou 1.** `RUNNER_PROCESS_RESTART` signale un redémarrage demandé : non géré pour l'instant.
- **Pause et reprise.** Les natives `Pause` et `Resume` sont trouvées mais pas encore appelées au passage par HOME.

## Où intervenir

- `gm_host.c` : séquence de démarrage, boucle d'images, tactile, manette.
- `gm_java.c` : réponses Java (`RunnerJNILib`, Build, AudioTrack, Double). Les `JAVA_UNHANDLED` du journal disent quoi ajouter.
- `gm_jni.c` : table JNI et modèle d'objets (tester avec `validation/test_jni.c`).
- `gm_audio.c` : AudioTrack vers audout, rééchantillonnage linéaire à 48 kHz.
- `yoyo_imports.c` et `tools/make_bindings.py` : imports libc propres à libyoyo.

## Tests hôte (Mac, zsh)

```sh
P=projet/source
B="validation/bouchons_hote.c $P/port_signals.c $P/final_imports.c"
cc -std=c11 -D_DEFAULT_SOURCE -I$P validation/test_jni.c $P/gm_jni.c -o /tmp/t_jni && /tmp/t_jni
cc -std=c11 -D_DEFAULT_SOURCE -D_DARWIN_C_SOURCE -I$P validation/test_memoire.c $P/port_memory.c $P/port_threads.c $P/diag.c ${=B} -o /tmp/t_mem && /tmp/t_mem
```

## 0.6.2 — chutes de fps
- Log 0.6.1 (preuves/boot-switch-0.6.1.log): 35–50 fps en partie, process_avg 19–29 ms, pics 0,3–5 s ; le jeu écrit save_data.json/global.json (+ Backup) plusieurs fois par manche, depuis le thread du jeu.
- Sauvegardes différées (source/save_async.c) : un fopen en écriture sous files/ va en mémoire, le fclose confie les octets à un thread d'écriture (cœurs 1-2). Toute autre opération sur files/ (lecture, stat, rename, remove) attend la fin de la file ; les sorties la vident. Fichier `sync-saves` = retour à l'écriture directe.
- GPU au maximum du mode (768 MHz en dock, 460,8 MHz en portable) et mémoire à 1600 MHz, valeurs d'origine remises à la sortie ; suit le dock/undock. Fichier `no-gpu-boost` = désactivé.
- Trace des built-ins GML (wrapper sur chaque CallLegacyFunction) désactivée par défaut ; fichier `gml-trace` pour la remettre. Les hooks on_switch, input_create et SetConnected restent actifs.
- Sauvegarde copiée avant le test : sortie/sauvegardes/2026-12-08c (ne pas publier).
- sys-clk est installé sur la console : un profil sys-clk pour le titre qui lance hbmenu peut écraser ces horloges.

## 0.6.3 — mesure CPU / GPU
- Log 0.6.2 : sauvegardes différées OK (SAVE_ASYNC, plus aucun blocage d'écriture) ; GPU 307→460,8 MHz en portable. Menu stable à 60 fps (process 16,4 ms = attente vsync incluse dans process). En partie : fenêtres à 13–25 fps (process 40–80 ms) quand il y a beaucoup d'entités.
- PERF ajoute game_cpu (temps CPU du thread du jeu par image, svcGetInfo ThreadTickCount), wait (process − game_cpu : GPU/vsync/verrous) et les horloges CPU/GPU réelles par fenêtre (détecte un sys-clk qui écrase).
- Fichier `gpu-768` : GPU à 768 MHz aussi en portable, pour tester si les chutes viennent du GPU.
- Plafond à 45 fps : non retenu (45 ne divise pas 60 Hz → saccades ; la logique du jeu suit les images, donc un plafond ralentirait le jeu sans aider les passages à 15–25 fps).

## 0.6.4 — profileur
- Log 0.6.3 (sys-clk : GPU 614 MHz, réglé par l'utilisateur) : les images lentes sont du temps CPU du thread du jeu (game_cpu 50–82 ms, wait 1–2 ms). Le GPU n'est pas en cause : test gpu-768 abandonné.
- source/nx_prof.c : toutes les 2 ms pendant Process, un thread sur les cœurs 1-2 met le thread du jeu en pause (svcSetThreadActivity), lit pc/lr et remonte la chaîne x29 (libyoyo garde les frame pointers), puis le relance. Sortie : PROF_PC (temps propre) et PROF_IN (inclusif) en offsets Y+ (libyoyo) / H+ (hmd.elf). Fichier `no-profile` = désactivé.
- Résolution hors console : `projet/tools/prof_resolve.py boot.log libyoyo.so projet/hmd.elf` (libyoyo extrait de l'APK, jamais dans le dépôt).

## 0.6.5 — synchronisation et TLS
- Profil 0.6.4 (preuves/boot-switch-0.6.4.log, ~1 M échantillons, jusqu'à 720 entités, « déjà jouable ») :
  - o_cakeframes_Draw_64 (interface Cakeframe : cadres, texte SDF) ≈ 48 % inclusif ;
  - YYObjectBase::InternalGetYYVarRef 12 % en temps propre (accès aux variables de structs GML) ;
  - Mesa/nvc0 ≈ 7 % ; GC ≈ 2–4 % ; Timing_Sleep (limiteur du runner, temps libre) 18 %.
  Le temps est du code du jeu et du runner, pas du port.
- Côté port : verrous, conditions, sémaphores et rwlocks attendaient par sommeils de 0,5–1 ms. Ils dorment maintenant dans le noyau (svcWaitForAddress) et sont réveillés par celui qui libère (svcSignalToAddress). Un compteur d'attente par objet (mots réservés des structures bionic) évite l'appel système quand personne n'attend, et un plafond de 2 ms sert de filet.
- guestGetSpecific (appelé par __emutls_get_address à chaque accès thread_local) sans mutex.
- Profileur désormais à la demande : fichier `profile` dans switch/hmd. Pour les adresses H+, la base de l'hôte vaut l'adresse ?0x… de svcSleepThread moins 0x414c30 (__start__ vaut 0 dans le binaire).

## 0.6.6 — régression 0.6.5
- Log 0.6.5 : « ça lag plus » ; game_cpu bas (4–9 ms) mais wait 11–18 ms, fps 40–57 (0.6.4 : ~58 à charge égale). Sauvegardes intactes (save_data.json petit = nouvelle partie, déjà le cas en 0.6.4).
- Cause probable : gcSignal appelait svcSignalToAddress en tenant list_guard ; le thread réveillé voulait aussitôt list_guard pour se retirer, le trouvait pris et dormait 0,5 ms (pause_short). Correctif : réveils après libération du garde (adresses collectées ; un réveil sur une pile quittée est sans effet), et take_list tourne (yield, puis svcSleepThread(0)) avant de dormir.
- Fichier `old-sync` : remet l'attente par sommeils de 0,5 ms (comportement 0.6.4) pour comparer.

## 0.6.7 — retour à l'attente de la 0.6.4
- Log 0.6.6 (40 s) : 40–43 fps avec game_cpu 4,6–12,8 ms et wait 11–17 ms ; l'utilisateur constate encore plus de lag qu'en 0.6.4.
- Les attentes noyau (svcWaitForAddress/svcSignalToAddress) passent derrière le fichier `fast-sync` ; par défaut, attente par sommeils de 0,5 ms (verrous, conditions, sémaphores) et 1 ms (rwlocks), comme en 0.6.4. Le fichier `old-sync` n'existe plus.
- Gardé : guestGetSpecific sans mutex, sauvegardes différées, horloges, profileur à la demande.
- Hypothèse non vérifiée : réveiller tout de suite les workers du runner les ferait se disputer davantage le thread de jeu ou ses verrous. Le sommeil de 0,5 ms les regroupait peut-être.

## 0.6.8 — préchargement des textures
- Log 0.6.7 : 55–59,5 fps hors démarrage ; petits lags dans les premières manches (pics process 100–260 ms), puis stable après 2–3 manches.
- Le runner crée la texture GL d'une page au premier dessin. À la 20e image, toutes les pages (tex_numb) passent par GR_Texture_Preload (vérifié : GR_Texture_Exists → GR_Texture_Get → Graphics::PreLoadTexture si pas encore chargée). Log TEX_PRELOAD. Fichier `no-preload` = désactivé.
- SLOW_FRAME : images ≥ 50 ms après la 60e, avec envois de textures et compilations/liaisons de shaders de l'image (wrappers glCompressedTexImage2D, glTexImage2D, glCompileShader, glLinkProgram).

## 0.6.9 — décodage ASTC sur 3 cœurs
- Log 0.6.8 : TEX_PRELOAD pages=38 uploads=0 (le préchargement ne charge rien ; cause non cherchée, laissé en place, sans effet). SLOW_FRAME : les gros pics sont des glCompressedTexImage2D ASTC 6x6 : 7288 KB (page 4096², 20 pages dans game.droid) ≈ 760–820 ms, 22777 KB ≈ 2,7 s. Aucune compilation de shader.
- Mesa accepte l'ASTC mais le décode lui-même sur le CPU en RGBA8 (_mesa_unpack_astc_2d_ldr présent dans hmd.elf). Notre décodeur (astc.c) : 133 ms par page 4096² sur un i5 du Mac (≈ 450 ms estimés sur A57).
- gm_gl.c parallel_decode : pour glCompressedTexImage2D ASTC (pas les sous-images), allocation RGBA puis tours de 3 bandes de 256 lignes (thread de jeu + 2 aides sur cœurs 1-2), envoi glTexSubImage2D par le thread de jeu. Mêmes pixels et même mémoire que Mesa. Découpage vérifié identique au décodage complet (bench sur une vraie page, tailles partielles). Log ASTC_PARALLEL. Fichier `mesa-astc` = ancien chemin.

## Bilan fps (0.6.9, retenue)
- Log 0.6.9 : pages 4096² en 200–470 ms (0.6.8 : 760–820 ms) ; pire pic de 1re manche 1,2 s (0.6.8 : 2,9 s) ; 56–60 fps ensuite. L'utilisateur trouve le jeu « très bien » hors 1re manche.
- Préchargement de toutes les pages à l'écran de chargement (~5 s de plus) proposé puis refusé (« ça suffit ») : ne pas le refaire sans demande.

## 0.7.0 — préchargement réel + barre de progression
- L'utilisateur finit par demander le préchargement, avec une barre de progression.
- Graphics::PreLoadTexture est une fonction vide dans ce runner (`ret`) : GR_Texture_Preload ne fait rien, d'où uploads=0 en 0.6.8.
- Chemin réel : Graphics::PrefetchTexture(Texture*) (0x174c340). Si la texture GL est absente (Texture+32 == -1), il appelle le chemin de création (_CreateTexture → LoadTextureFromASTC : glGenTextures dans Texture+32, données ASTC en Texture+72).
- Pages : tex_textures+8 → tableau d'entrées ; entrée+44 = valide ; entrée+0 = Texture*.
- Déclenchement à la 20e image, nouvel essai toutes les 120 images (4 essais au plus) tant que des pages n'ont pas encore leurs données. Barre de progression dessinée entre deux pages (clears en scissor sur le framebuffer 0, état restauré), puis eglSwapBuffers.
- Logs TEX_PRELOAD scan / made. Fichier `no-preload` = désactivé.

## 0.7.1 — image de chargement derrière la barre
- Log 0.7.0 : TEX_PRELOAD made=33 en 6,6 s (209 Mo d'ASTC), à la 20e image. Plus aucun envoi de grande page en partie (SLOW_FRAME restants : logique du jeu, surfaces 3840×2160). 2 pages sans données au début, dont 1 rattrapée par les nouveaux essais.
- Demande : le préchargement « en même temps que l'image » (splash.png de l'APK, la même que l'écran de démarrage).
- Fond : texture splash attachée à un FBO à nous, copiée à l'écran par glBlitFramebuffer (recadrée pour remplir, retournée en Y). Barre par-dessus. Bindings read/draw restaurés, FBO et texture supprimés après le préchargement (log LOADING_BG).
