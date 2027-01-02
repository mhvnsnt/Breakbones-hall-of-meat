# g30 · Intégration des neuf lots

**READ** désigne les références Git et le code lus. **MEASURED** désigne les exécutions locales sur Mac arm64. **COMPUTED** désigne les écarts et comparaisons calculés sur ces sorties. Aucun passage sur Vita.

## READ · Provenance

Branche locale `feat/g30-perf-unified`. Le code mesuré est `122760e0fef2d91241417262d4ec26a2d3672d54`. La référence de compilation est le tag `gameplay-g28-green`, `6f621e74ab44cb9bfa38d0a199d084a4e4ddccf4`. Entre ce tag et les points de départ Mac `d27d32d96` et `51c39bbe0`, seules des routes et une page du registre changent. Les deux lecteurs utilisent les mêmes routes de la fusion, y compris celle de Factory.

| Lot | Pointe de revue | Intégration |
|---|---|---|
| 1 · Streaming, musique et copies | `03fae1e1518b05f43f77d516a6013d47b51bee67` | `b30099e6` |
| 2 · Kismet et tampons audio | `8aa5e16b1c5232f3347cdad7b3c501e7d2cd4685` | `ac137e48` |
| 3 · Mixage mono filtré | `13f012e26b3fc21a4e11fede7aad849c59d2b533` | `69d91929`, `a12ef730` |
| 4 · Collision | `046e056a88dc341f3bc4c6a2fff1233ae0335d05` | `6186894c` |
| 5 · Tables de propriétés | `c7c52c3397eefb1c0b88786fab61a4d5d12a9c87` | `89914f3e` |
| 6 · Animation et pose | `041a471659f00c67b74ac9b005614c0e6ea9288c` | `68f48981` |
| 7 · Acteurs, monde et particules | `8e0d21e41b2c2d7f8e10ba2c9ff6f14e2b72811d` | `09f519e6` |
| 8 · Chargement et lectures | `401adfefb84611cd89d1c7fe1eacbc5a46b0724b` | `7e18740e` |
| 9 · Rendu, temporisateurs et VM | `afeaa373210e5a0c97a62b94af89c8c379f000e2` | `677190c2` |

La pointe Mac du lot 1, `750b4ae84`, a le même code moteur que la version revue. Son contrôle supplémentaire du démarrage à froid de la musique est conservé dans `122760e0`. La branche Mac nommée `g30-hotzones` désignait une route. Les deux objets du lot 2 ont été rétablis à partir des diffs de revue et des métadonnées PC. Leurs identifiants Git complets correspondent à `e50a2232b74437bd6f2992134b7be95b448808ef` et à la pointe du tableau.

Le lot 3 partait de `ad42c24b266519ed4de508dfb52080256ed87a9d` sur PC. Il manque le prérequis `199c45a83` du bundle local. L’ascendance complète des neuf branches n’a donc pas pu être vérifiée. Les trois fichiers de départ du lot 3 correspondent à la référence. Les deux diffs publiés dans la revue PC ont été appliqués séparément, sans les changements d’éclairage du train. Les identifiants Git abrégés des fichiers ont été vérifiés avant et après application isolée. Pour le code de `1e078e4abf7a6e7f5036770609a674ee2fe65b04`, le résultat attendu est `ac40220bf` pour le mixeur et `427b1bdd5` pour son test. Pour la documentation, il est `0e581e90b`. La fiche finale cite le commit de code local. Les deux SHA PC du lot 3 ne sont pas des ancêtres de HEAD.

Le seul conflit de fusion concernait les deux descriptions de tests dans `perf-property-lookup-table.md`. Les deux ont été conservées. Régénération par `python3 tools/engine_register.py` puis `python3 tools/engine_register.py --check 6f621e74a` avec Python 3.15. Le contrôle porte sur 674 fiches et renvoie 0.

## MEASURED · Données de test

Les deux compilations Release utilisent la révision normale du moteur, sans révision d’essai. Les outils de chaque version ont recuit les données de démarrage des cinq chapitres dans deux arborescences privées. La référence a réutilisé les collisions déjà signées pour sa révision lorsqu’elles étaient disponibles. La fusion a recuit les 69 ensembles. Le chapitre 9 charge aussi sept paquets de menus recuits. Les contrôles de démarrage donnent Flight 24/24, chapitre 4 27/27, Mall 26/26, Factory 20/20 et chapitre 9 30/30. Les animations communes hors packs de chapitre conservent leurs lectures normales depuis les paquets sources.

| Révision | Identifiant du moteur |
|---|---|
| Référence | `c3455b7933f7912012e59e8d9edf1f10898223e320908a023fd79af7cbab87d3` |
| Fusion | `b9cd8548ef982805cd3837be26f6ec0c5114e3862cca116444e8b8ebedaa2a09` |

**COMPUTED** · Égalité des 1 043 fichiers ALC3, des 69 listes de niveaux et des 69 index après vérification des signatures. Les 127 AMB1 et les 5 ANP1 concordent après contrôle puis exclusion de la révision et du CRC d’en-tête. Les fichiers d’une révision ne doivent pas être installés tels quels pour l’autre.

## MEASURED · Tests

La suite publique de référence enregistre 2 754 cas, dont 1 526 réussis, 4 partiels et 1 224 ignorés. La fusion enregistre 2 774 cas, dont 1 544 réussis, 4 partiels et 1 226 ignorés. Aucun échec. La comparaison par nom retrouve exactement le statut des 2 754 cas communs. Les deux nouveaux cas ignorés sans données, la recherche des variables Kismet et la musique à froid, passent avec les fichiers locaux. Les tests partiels et ignorés restent hors preuve. Chaque binaire de tests appelle le `me_pack_container` de son propre build.

Les exécutions Release isolées avec les données requises donnent 56/56 cas `vm_`, 51/51 `package_`, 9/9 `mepak_` et 20/20 nouveaux tests avec `--no-skip`. Le filtre public `me_` donne 487 réussites, 1 partiel, 720 ignorés et aucun échec. Les filtres se recouvrent. Le contrôle de préparation de l’arène de Factory réussit aussi. Une série privée complémentaire de 26 cas couvre notamment les arrivées et les apparitions de Flight, les particules et les dégâts. Le premier lancement de `me_sp01_td_factories_spawn` a été interrompu par une collision Edge v3. Après cuisson locale v7, ce test et `test_me_pain_edge` passent. La suite privée intégrale reste hors périmètre des résultats.

## MEASURED · Parcours et audio

Une paire par parcours, hôte Release, `ME_GC=indexed`, coûts, particules, caméras, ticks, `ME_ROUTE_STATE_HASH=1000`, `ME_SKIN_HASH=1` et `ME_ROUTE_DRAWS=1`. Chapitres avec les graines et entrées des manifestes, variantes `patient`, chargement console et `AMR_STREAM_UNITS=8192`. Menus réels sur le chapitre 9. Deux sondes privées dérivent des lecteurs de chaque révision. Elles fixent la file du port audio simulé à 8 192 trames et enregistrent la taille et le SHA-256 du bloc stéréo int16 après conversion dans `AudioMixer::tick_frames`. Elles laissent le mixage et les lectures sur leurs threads. Cette instrumentation est absente de l’ELF.

**COMPUTED** · Égalité octet par octet des fichiers de ticks, de caméras, d’états, d’empreintes des sommets, de dessins et de niveaux de détail. Vérification des champs numéro d’image, zone, point de contrôle, empreinte physique, pas, acteurs et appels de collision à chaque tick, puis du monde final. L’état compare les dates de rendu à chaque tick et les propriétés tous les 1 000 ticks. L’égalité des empreintes couvre les données exportées. Elle ne constitue pas une comparaison exhaustive de la mémoire.

| Parcours | Ticks | Blocs PCM | Trames stéréo | Monde final | Code des deux lecteurs |
|---|---:|---:|---:|---|---:|
| Flight | 16 382 | 16 382 | 26 211 201 | `842909691c482501` | 0 |
| Ch. 4 | 23 131 | 23 131 | 37 009 601 | `0a9528133f3176bb` | 1 |
| Ch. 5 | 25 621 | 25 621 | 40 993 602 | `3b0768009500048a` | 1 |
| Ch. 6 | 19 481 | 19 869 | 31 790 401 | `38475b705a57fb95` | 0 |
| Ch. 9 | 24 301 | 24 301 | 38 881 602 | `a198b5b39ea6754d` | 1 |

Préfixes SHA-256 communs aux deux exécutions. La colonne PCM porte sur les tailles et les SHA-256 de chaque bloc.

| Parcours | Ticks | Caméras | États | Sommets | PCM |
|---|---|---|---|---|---|
| Flight | `5254237e3d4a7441` | `17850804f5347629` | `1079458d5d973afe` | `8f523002eeb45221` | `494f310d0497ba02` |
| Ch. 4 | `a231b7d73adb2bef` | `0fd4bf5e39d572df` | `c747985252a126af` | `eefa06c1702eae39` | `f0c23104693c1ff3` |
| Ch. 5 | `e46d01e0b4bfd678` | `aab3c2ea1a378530` | `8aebfc6c18da4b4c` | `029b5db126696859` | `afd65ac68cd8316e` |
| Ch. 6 | `7f713d996c4db1db` | `0cf21cc46f362231` | `f39605554d4b0cdf` | `aa511d336b61ac86` | `55e2432281a40a22` |
| Ch. 9 | `a55131a5e2d550d9` | `d6b0fb38060babbf` | `1e15ce340f996b5d` | `564d61cbabcfc5a5` | `9de5766ef2545f27` |

**COMPUTED** · 108 916 ticks de jeu, 109 304 empreintes de sommets par image et 109 304 blocs PCM identiques, soit 174 886 407 trames stéréo par lecteur. À Factory, l’attente des niveaux ajoute 143 puis 245 images hors ticks joués. Ces images continuent de produire du son et des sommets. La cadence réelle de la sortie audio et les pénuries sur carte restent à mesurer.

Les deux lecteurs signalent les mêmes défauts. Le chapitre 4 traverse en plus la zone 13 et atteint `Train_Ride_End`. Mall manque la zone 7 et atteint `LastCP`. Au chapitre 9, l’audit de dessin signale un maillage manquant sur `TdBotPawn_Assault_217` à l’image 5 316. Un contrôle supplémentaire avec les deux lecteurs Release sans cet audit termine à `End_game`, code 0 de chaque côté, avec les mêmes ticks, caméras, états et monde final. Ces résultats établissent la parité des parcours testés, y compris les échecs de référence.

## MEASURED et COMPUTED · Mémoire et coût hôte

Avec `ME_ROUTE_LIMIT=measure`, une paire Flight complète sur les lecteurs Release donne un maximum de 245 323 600 → 241 404 048 octets à Avenue, soit −3,74 Mio. À Plaza, en fin de parcours, le tas passe de 210 415 760 à 206 645 184 octets, soit −3,60 Mio. Ce sont les champs hôte `host_peak` et `host_used`.

Cinq paires par fenêtre, ordre alterné AB puis BA, 900 ticks par version et par paire. Les valeurs sont les médianes des moyennes des 900 appels à `game.tick_pad(pad)`. Les sondes lisent `thread_selfcounts`, `CLOCK_THREAD_CPUTIME_ID` et `CLOCK_MONOTONIC_RAW`. Le mode `ME_ROUTE_HEAP=1` écarte le vérificateur de balayages `HullWatch` des deux lecteurs. Les prélèvements du tas restent hors de l’intervalle. La première série exploratoire avec ce vérificateur est exclue. Les états et mondes finaux concordent par paire.

| Fenêtre | Instructions/tick | Écart | CPU en µs/tick | Écart | Temps écoulé en µs/tick | Paires CPU plus rapides |
|---|---:|---:|---:|---:|---:|---:|
| Mall_Ambush | 12 449 392 → 12 267 436 | −1,46 % | 1 244,38 → 1 226,58 | −1,43 % | 1 245,56 → 1 227,70 | 5/5 |
| After_Ambush | 11 969 526 → 11 898 443 | −0,59 % | 1 183,07 → 1 176,16 | −0,58 % | 1 184,46 → 1 177,43 | 3/5 |
| factory_sniper | 8 154 237 → 8 134 351 | −0,24 % | 836,10 → 856,63 | +2,46 % | 836,60 → 857,00 | 2/5 |
| Avenue | 3 925 257 → 3 905 006 | −0,52 % | 444,30 → 437,66 | −1,49 % | 444,65 → 438,03 | 2/5 |

Le nombre d’instructions baisse dans 20 paires sur 20. Le temps CPU médian de Factory augmente. La compilation ARM simultanée et les variations de fréquence limitent l’interprétation des temps, particulièrement quand deux ou trois paires seulement vont dans le même sens.

### Démarrage

Médianes de cinq paires par ligne, même série que ci-dessus. Pour Mall, la ligne utilise les démarrages de `Mall_Ambush`. Les mesures commencent à l’entrée de `Sp01VitaSession::boot` et se terminent à son retour, avant la reprise au checkpoint. Le cache du système n’est pas purgé. Les allocations comptent les appels C++ du thread de jeu dans l’allocateur du lecteur. Les `fseek` comptent les repositionnements de `PackageFile` après ouverture. Les appels physiques à la carte restent inconnus.

| Route | CPU en ms | Temps écoulé en ms | Repositionnements | Écart | Allocations C++ | Écart |
|---|---:|---:|---:|---:|---:|---:|
| Flight | 380,26 → 354,27 | 383,49 → 354,27 | 1 268 → 354 | −72,08 % | 977 554 → 894 802 | −8,47 % |
| Mall | 412,16 → 395,50 | 412,18 → 395,55 | 1 323 → 379 | −71,35 % | 1 049 880 → 953 251 | −9,20 % |
| Factory | 350,14 → 357,69 | 361,87 → 357,74 | 1 298 → 370 | −71,49 % | 945 254 → 867 287 | −8,25 % |

Le nombre de repositionnements et les allocations baissent dans chaque paire. Le temps CPU médian du démarrage de Factory augmente de 2,16 %.

### Deuxième série sans compilation dans cette branche

Même protocole, cinq nouvelles paires par fenêtre après les compilations et les tests instrumentés. La machine reste partagée. Les deux séries sont présentées séparément.

| Fenêtre | Instructions/tick | Écart | CPU en µs/tick | Écart | Temps écoulé en µs/tick | Paires CPU plus rapides |
|---|---:|---:|---:|---:|---:|---:|
| Mall_Ambush | 12 433 053 → 12 260 067 | −1,39 % | 842,26 → 816,50 | −3,06 % | 843,96 → 817,34 | 5/5 |
| After_Ambush | 11 953 812 → 11 898 516 | −0,46 % | 777,18 → 785,54 | +1,08 % | 777,95 → 786,42 | 1/5 |
| factory_sniper | 8 152 730 → 8 131 502 | −0,26 % | 574,17 → 557,63 | −2,88 % | 574,53 → 557,89 | 3/5 |
| Avenue | 3 911 915 → 3 899 527 | −0,32 % | 292,51 → 290,49 | −0,69 % | 292,78 → 291,48 | 3/5 |

| Démarrage | CPU en ms | Temps écoulé en ms | Repositionnements | Allocations C++ |
|---|---:|---:|---:|---:|
| Flight | 260,36 → 246,90 | 260,42 → 247,03 | 1 268 → 354 | 977 554 → 894 802 |
| Factory | 253,59 → 242,64 | 253,64 → 242,69 | 1 298 → 370 | 945 255 → 867 290 |
| Mall | 286,88 → 271,94 | 286,95 → 272,01 | 1 323 → 379 | 1 049 879 → 953 250 |

Sur les deux séries réunies, la fusion exécute moins d’instructions dans 38 paires sur 40. Elle réduit le temps CPU de `Mall_Ambush` dans 10 paires sur 10. Les médianes de `factory_sniper` et de `After_Ambush` changent de sens entre séries. Le gain temporel sur ces deux fenêtres n’est donc pas établi. Le nombre d’appels à `fseek` et les allocations de démarrage baissent dans les 40 paires.

## MEASURED · Mémoire et comportement indéfini

Campagnes distinctes sur Mac arm64. La compilation Apple Clang utilise `-O0 -g0 -DNDEBUG -fsanitize=address,undefined -fno-omit-frame-pointer`, avec arrêt au premier diagnostic, détection des dépassements de conteneur et trace UBSan. L’autre campagne charge le runtime LLVM LeakSanitizer dans les exécutables Release, avec contrôle de sortie et code d’erreur 23 en cas de fuite.

Les deux campagnes reprennent les filtres `vm_`, `me_`, `mepak_` et `package_`, les 20 nouveaux cas et celui de l’arène. Le cas `me_timer_releases_string_locals` exerce le cycle de vie des chaînes de `ParmBuf` allouées par `str_set`. Le cas `vm_decoded_code_aligns_parameters_and_round_trips_negative_offsets` couvre l’alignement et les décalages négatifs. Les filtres ont les mêmes résultats qu’en Release, y compris les exclusions de `me_`. Aucun diagnostic ASan, UBSan ou LSan sur les cas exécutés.

Sur Flight, profil sans coût, sans dessin instrumenté ni particules ajoutées, LLVM LSan et `/usr/bin/leaks --atExit` terminent chacun le parcours complet avec le code 0. Leurs traces d’état ont la même empreinte SHA-256 `7916a2b20c443e8dbcf67b1a38d09d36e6f37cd043267db611c1924f54841870` et le même monde final `f9e9e55d73c9b258`. LSan signale la vérification et aucune fuite. Apple indique 0 fuite et 0 octet perdu, avec une restriction de lecture du contenu de la mémoire du processus.

Le lecteur ASan et UBSan termine la fenêtre `window Start 40` de Flight avec 24/24 AMB1, 1 200 ticks observés, le monde final `76825be3a335fd86`, le code 0 et aucun diagnostic. Cette exécution instrumentée couvre la fenêtre de départ uniquement.

## MEASURED · Commandes et pixels sur Mac

Le banc de [soumission GXM du lot 9](../g30-gpu-gxm-strset/measure.py) a été exécuté avec la référence `6f621e74a`, les objets Release de chaque version et les caméras de la même paire de parcours. Il extrait deux boucles de soumission de scène de `draw_frame`, remplace les ressources GXM par des identifiants et compare les commandes et les compteurs. Le contrôle logiciel compare séparément chaque octet RGBA à 960 × 544. Chaque ligne représente 90 vues consécutives. Les deux contrôles concordent sur 360/360 vues. Il ne s’agit pas d’une lecture du framebuffer Vita.

| Scène | Zone | Images | Commandes, SHA-256 abrégé | RGBA, SHA-256 abrégé | Allocations sur 90 vues |
|---|---|---|---|---|---:|
| scaffolding_stat | E7 | 12 655–12 744 | `deae2a67af648952` | `11e19669e5b1d198` | 20 → 0 |
| Mall_Ambush | E9 | 18 989–19 078 | `03c5539bf8159c54` | `ea8680a01e273e5a` | 116 → 0 |
| TO_arena | E5 | 12 398–12 487 | `9e0704b6bbf54aaf` | `55a697b1920de70d` | 14 → 0 |
| Avenue | E7 | 14 403–14 492 | `82ae18d896c0aea0` | `dc3126fbd65253a9` | 117 → 0 |

Les quatre passages alternés par version donnent aussi zéro allocation de la fusion dans les répétitions instrumentées. Les 9 450 fichiers VTX1 séparés examinés dans les cinq arborescences de textures et de personnages comprennent 8 998 fichiers BC1 à BC3. Pour les 53 255 niveaux de mip examinés, aucune dimension NPOT en pixels ou en blocs et aucune plage hors fichier. Ce contrôle ne parcourt pas les textures éventuellement présentes uniquement en conteneur.

## MEASURED · ARMv7 et distribution

VitaSDK GCC 15.2.0, Cortex-A9, VFPv3, CMake Release, Ninja `-j2`, `ME_VITA=ON`, `ME_AUTO_PLAYER=ON`, tas de 272 Mio, `ME_TRIAL=0`, contraction flottante désactivée. Le contrôle de la copie des sources ARM contre l’archive du commit mesuré ne relève aucun écart. L’index des sources du moteur correspond au build hôte.

| Section de l’ELF en octets | Référence | Fusion | Écart |
|---|---:|---:|---:|
| .text | 7 787 748 | 7 775 066 | −12 682 |
| .rodata | 504 960 | 504 960 | 0 |
| .data | 5 466 | 5 466 | 0 |
| .bss | 503 888 | 503 904 | +16 |

`arm-vita-eabi-objdump -d -C` ne montre aucune instruction FMAXNM, FMINNM ou de multiplication-addition fusionnée. Aucun symbole WaveOut dans l’ELF ni dans le lecteur hôte. Les deux tests de `tests/test_post_waits.py` passent avec `ME_RENDER_OBJECTS` pointant sur les objets ARM. En complément, vérification des 348 relocalisations d’appels et sauts de `draw_frame` et de ses blocs associés. Zéro appel direct à `operator new`, `malloc`, `calloc`, `realloc`, `fopen` ou `fclose`. Une première recherche par sous-chaîne a aussi trouvé quatre sites STL `_M_realloc_append`. Le contrôle du nom de symbole complet les distingue de `realloc`. Ces sites de croissance de vecteurs restent présents. Les appels indirects et allocations dans les fonctions appelées exigent une mesure dynamique sur le matériel.

Artefacts locaux sous `lanes/g30-unified/arm/vita/`, hors dépôt. Les 185 entrées ZIP passent le contrôle CRC. L’exécutable `eboot.bin` du VPK correspond à celui du build.

| Fichier | Octets | SHA-256 |
|---|---:|---|
| `me_vita` | 13 453 760 | `cb8e9b49083ebf43f924312e428d397b228aa1d4afeba42706e6145b33493004` |
| `me_vita.vpk` | 6 773 336 | `b18a4fe14c2de75e92593d0dbb0b39848d539e0d2d1d588ec5b262471e1c819f` |

## Limites de la revue

Comparaison entre deux versions du port sur Mac. Les chiffres ne mesurent ni la parité avec un nouvel enregistrement PC retail, ni le temps GPU, ni les saccades sur Vita. Avant un essai, préparer les données avec la révision de la fusion via la procédure de déploiement. Mesurer sur les mêmes routes la mémoire libre, la première image, le débit audio et les temps de trame, en séparant démarrages à froid et à chaud. La revue finale et l’accord du propriétaire restent à obtenir.
