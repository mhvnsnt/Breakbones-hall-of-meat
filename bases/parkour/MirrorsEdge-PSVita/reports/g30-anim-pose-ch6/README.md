# g30 nº 6 · Animation, pose et audit de Factory

Code candidat `21cbe904`. Base locale `51c39bbe0a587f859f271a59dc2e72e3ff39694f`. Calculs sur Mac Apple M5 arm64 en Release avec contraction flottante désactivée. Les 3,1 ms et 2,2 ms de Mall ainsi que les 2,7 ms ou plus de Factory viennent du signalement console. Aucune mesure de durée sur Vita dans cet essai.

## MEASURED · Profil initial

Échantillonnage du thread de simulation à intervalle demandé de 50 µs dans deux fenêtres indépendantes de 900 ticks démarrant au checkpoint. La sonde locale de me_auto_player filtre la phase exclusive courante avec perf::root_border et désactive la lecture des compteurs pendant l'échantillonnage. Attribution au symbole qui contient le compteur de programme, via tools/route_cost.py samples.

| Fenêtre | Phase | Échantillons | Principaux coûts propres |
| --- | --- | ---: | --- |
| Mall_Ambush | animation | 664 | me_tick_anim_nodes 54,97 %, AnimTreeRuntime::tick 9,19 %, find_sequence_object 8,43 % |
| factory_sniper | animation | 454 | me_tick_anim_nodes 55,29 %, AnimTreeRuntime::tick 7,05 %, find_sequence_object 6,83 % |
| Mall_Ambush | pose | 1 060 | evaluate_pose 58,02 %, clip_bone 7,26 %, PlanWriter::visit 6,04 % |
| factory_sniper | pose | 643 | evaluate_pose 34,84 %, fonction anonyme 8,24 %, root_at 6,69 %, clip_bone 6,38 %, sans symbole 10,11 % |

Dans la boucle de visite, la recherche du bit suivant et le réveil d'un enfant imposaient décalages et mises à jour de mots de 64 bits. Un octet par entrée conserve le même ordre de visite et les mêmes règles de réveil. Cela coûte N octets utiles au lieu de 8 × plafond(N/64) pour N entrées. Le parcours des groupes réutilise la liste ordonnée des séquences et lit toujours le nom courant. Le tableau redondant de S indices de quatre octets disparaît.

Pour les poses, la constitution d'un second ensemble de lecture et d'écriture parcourait à nouveau toutes les étapes pour effacer quelques poids. Un seul effacement contigu des poids du squelette courant couvre aussi les os écrits par Bind. Les contributions, les masques de calcul, les rotations et leur ordre ne changent pas. Le mode de référence lent garde son comportement. Aucune exclusion selon la visibilité, aucune réduction de fréquence ni précision. Les variantes d'indexation supplémentaires, la variante à mots de 32 bits et la fusion de calculs de racine ont été écartées faute de gain établi.

## MEASURED · Coût hôte

Mesure des champs own[RootAnimTree] et own[RootPose] de RootTick dans une copie temporaire de l'outil hôte. Les phases imbriquées sont déduites. Deux modes distincts comptent les instructions du thread avec thread_selfcounts après étalonnage et les nanosecondes de steady_clock. Le compteur d'instructions et les durées ont des unités différentes. La charge concurrente du Mac affecte les durées.

Moyenne des instructions exclusives par tick dans les routes complètes, une passe par version.

| Checkpoint | Ticks de coût inclus | Phase | Base | Candidat | Variation |
| --- | --- | --- | ---: | ---: | ---: |
| Mall_Ambush | 18 544–19 523 (980) | Animation | 268 483,14 | 265 424,31 | −1,139 % |
| | | Pose | 314 418,25 | 310 653,30 | −1,197 % |
| | | Somme | 582 901,39 | 576 077,60 | −1,171 % |
| factory_sniper | 3 310–4 478 (1 169) | Animation | 239 460,26 | 235 709,24 | −1,566 % |
| | | Pose | 306 922,45 | 300 451,67 | −2,108 % |
| | | Somme | 546 382,71 | 536 160,91 | −1,871 % |

Fenêtres indépendantes de 900 ticks à partir de chaque checkpoint. Cinq paires par mode, en inversant l’ordre de passage à chaque paire. Chaque valeur est la médiane des cinq moyennes par tick. La somme est calculée avant la médiane. La dernière colonne compte les paires dans lesquelles le candidat exécute moins d’instructions ou prend moins de temps.

| Unité | Fenêtre | Phase | Base | Candidat | Variation | Paires en baisse |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| inst. | Mall_Ambush | Animation | 251 931,60 | 247 919,80 | -1,59 % | 5/5 |
| inst. | Mall_Ambush | Pose | 334 912,50 | 330 747,18 | -1,24 % | 5/5 |
| inst. | Mall_Ambush | Somme | 587 180,68 | 577 896,20 | -1,58 % | 5/5 |
| inst. | factory_sniper | Animation | 217 684,05 | 215 461,82 | -1,02 % | 5/5 |
| inst. | factory_sniper | Pose | 248 472,43 | 244 271,45 | -1,69 % | 5/5 |
| inst. | factory_sniper | Somme | 466 156,49 | 459 847,99 | -1,35 % | 5/5 |
| ns | Mall_Ambush | Animation | 241 847,45 | 223 260,72 | -7,69 % | 3/5 |
| ns | Mall_Ambush | Pose | 161 385,91 | 176 852,77 | +9,58 % | 2/5 |
| ns | Mall_Ambush | Somme | 368 136,41 | 400 113,49 | +8,69 % | 3/5 |
| ns | factory_sniper | Animation | 172 499,50 | 135 470,92 | -21,47 % | 4/5 |
| ns | factory_sniper | Pose | 111 438,99 | 124 931,87 | +12,11 % | 3/5 |
| ns | factory_sniper | Somme | 272 650,16 | 267 402,71 | -1,92 % | 3/5 |

Les temps moyens des passes varient fortement, entre 313 622 et 755 237 ns pour la somme à Mall et entre 221 290 et 403 691 ns à Factory. Le chronomètre inclut les interruptions sur cette machine partagée. Pour quantifier cette sensibilité, le tableau suivant donne également la médiane des cinq médianes de 900 ticks des mêmes passes, sans supprimer de tick.

| Fenêtre | Phase | Base (ns) | Candidat (ns) | Variation | Paires en baisse |
| --- | --- | ---: | ---: | ---: | ---: |
| Mall_Ambush | Animation | 108 291,5 | 104 104,0 | −3,87 % | 5/5 |
| | Pose | 78 749,5 | 76 334,0 | −3,07 % | 5/5 |
| | Somme | 193 249,5 | 183 164,5 | −5,22 % | 5/5 |
| factory_sniper | Animation | 75 040,5 | 71 103,0 | −5,25 % | 5/5 |
| | Pose | 43 249,0 | 42 310,5 | −2,17 % | 4/5 |
| | Somme | 130 604,0 | 126 999,0 | −2,76 % | 5/5 |

Le gain établi porte sur les instructions des deux phases, en baisse dans chacune des dix paires et sur les deux passages des routes complètes aux checkpoints concernés. Le temps typique baisse aussi. Le temps moyen de la somme à Mall monte de 8,69 % selon la première statistique. Ces chronométrages ne suffisent donc pas à conclure à une réduction de la durée moyenne des frames. Aucune conversion en millisecondes Vita.

## Comparaison des replays

Même code de sonde de part et d'autre. Flight suit tools/routes/flight.route. Les chapitres 4, 5, 6 et 9 suivent les routes des manifestes avec chapter_play.patient et leurs tables de streaming console, à 30 Hz, graines respectives 1, 1, 2, 1. Le mode de travail du lecteur emploie ME_GC=indexed, ME_ROUTE_COST=1, ME_ROUTE_STATE_HASH=1000, ME_ROUTE_TICKS=1, ME_SKIN_HASH=1 et, sur les quatre chapitres, AMR_STREAM_UNITS=8192. Activation du broadphase par le lecteur de coût. Les scènes, personnages et banques audio sont communs aux deux exécutions. Recuisson des collisions pour chaque révision normale, sans ME_TRIAL. Les données privées restent locales. Les lectures lentes sur absence de paquet scellé rendent ces essais impropres à mesurer les chargements console.

À chaque tick, tools/route_cost.py same compare la trajectoire, les comptes et les empreintes des acteurs (position, rotation, vitesse et physique). Comparaison binaire supplémentaire des traces d'entrée et de mouvement, du LastRenderTime des acteurs, des empreintes des sommets déformés et des caméras. La sonde écrit la position de l'œil et les deux champs de vision au format hexadécimal flottant, les trois angles en entiers, dès l'état initial. Comparaison des propriétés de tous les objets tous les 1 000 ticks et de l'empreinte finale du monde. Le rapport de jeu est comparé sur tous ses champs sauf memory_bytes. Les empreintes vérifient les données mesurées. Elles ne couvrent pas tous les octets de chaque objet à chaque frame ni les pixels.

| Route | Ticks identiques | Dernier checkpoint | Monde final commun | Code des deux versions |
| --- | ---: | --- | --- | ---: |
| Flight | 16 382 | Plaza | `e059bee6e80d630f` | 0 |
| Ch. 4 | 23 131 | Train_Ride_End | `38c8deb44a6fdedb` | 1 |
| Ch. 5 | 25 621 | LastCP | `8865c92243895c57` | 1 |
| Ch. 6 | 19 419 | Pursuit_chase_end | `6bdc4119556efb2d` | 0 |
| Ch. 9 | 24 299 | End_game | `7809d58b8b74e7a9` | 1 |

Les 108 852 ticks concordent, ainsi que les 108 857 lignes de caméra et de mouvement, état initial inclus. Les cinq rapports de jeu ne diffèrent que sur memory_bytes. Trois routes échouent aux critères du lecteur dès la base. Le chapitre 4 passe par la zone 13 en plus des zones des checkpoints, malgré la ligne finale « pass ». Le chapitre 5 atteint 23 833 ms d'immobilité pour un seuil de 5 000 ms. Le chapitre 9 compte une action manquante, Engine.UIAction_OpenScene. Aucun de ces critères n'a été désactivé.

Préfixes SHA-256 communs des fichiers de traces, en hexadécimal.

| Route | État | Mouvement et entrées | Caméra | Empreintes des sommets |
| --- | --- | --- | --- | --- |
| 01b | `4daafcd1dc1df0cd` | `5254237e3d4a7441` | `5b51f4efa41546fb` | `fa14941133892922` |
| 04 | `c7c010fb1fb3f0ba` | `a231b7d73adb2bef` | `d83bf93d81c60024` | `912963f2a6108f49` |
| 05 | `2c255240e8925c00` | `e46d01e0b4bfd678` | `86c6e67cbae5191e` | `b8a66b42220cdc1a` |
| 06 | `348a3cd68d5b66a1` | `0d0b02d467574e01` | `89bbaecdb8bb913a` | `7f2fa2fe8d3d7db3` |
| 09 | `f823bb64fdac65e6` | `23141e11bb9b0c4f` | `c17e7641d3c5609a` | `d5cbdd3176b00b3a` |

Le lot Flight déjà présent ne contenait pas le corps du policier au fusil attendu par le test me_flight_shotgun_officer_is_drawn_with_his_own_bones. Pour une seconde paire, les personnages ont été recuits depuis les neuf zones avec les corps, armes, personnages placés, marques et foule. Dans cette configuration les deux lecteurs atteignent Plaza en 16 382 ticks, code 0, monde `842909691c482501`. Préfixes des quatre traces dans le même ordre que le tableau ci-dessus, `1079458d5d973afe`, `5254237e3d4a7441`, `68200804963b7238`, `8f523002eeb45221`. Les empreintes de deux lots de données différents ne sont pas interchangeables.

### Contrôles indépendants des chemins optimisés

Les deux binaires donnent les mêmes compteurs avec ME_CHECK_ANIM_NODES=1 et ME_CHECK_POSE_CHAIN=1 sur deux fenêtres de 900 ticks.

| Fenêtre | Nœuds sautés | Visités | Sauts incorrects | Plans | Os comparés | Écarts sur os | Écarts de racine |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Mall_Ambush | 262 570 | 551 126 | 0 | 12 385 | 94 629 | 0 | 6 |
| factory_sniper | 253 245 | 449 531 | 0 | 10 118 | 78 029 | 0 | 3 |

Le compteur wrong_roots mesure la différence entre le mouvement de racine du plan et celui de l'évaluation immédiate de l'arbre vivant dans un même exécutable. Les 6 et 3 divergences existent avant cette modification et subsistent. Les empreintes de simulation avant et après concordent. La parité absolue de ces deux méthodes internes reste ouverte.

## Tests hôte

- Les deux versions donnent exactement les mêmes statuts par nom pour amr_unit_tests me_ sans variables privées. Sur 1 196 cas, 476 passent, 1 reste partiel (me_loose_prop_waits_for_its_switch), 719 sont ignorés et aucun n'échoue.
- Avec les données locales, 40 tests ciblés distincts passent sur les deux versions, dont les huit tests de glissade, les poses, les policiers, les armes, les arbres et Matinee. Le cas du policier au fusil échouait sur la base avec le lot incomplet. Il passe sur les deux versions avec les personnages recuits. Le test me_pose_chest_of_armed_faith_follows_the_pc reste ignoré faute de la paire de traces ME_POSE_PC et ME_POSE_AIM attendue. La suite privée intégrale reste non vérifiée.
- Candidat seul, les 19 tests animtree_ et les 5 drawn_poses passent. Le filtre pose_ donne 19 réussites et 17 cas ignorés sans données. Les filtres se recouvrent.
- Le test pose_plan_reuses_weights_across_skeleton_sizes_and_a_bind compare un espace de travail réutilisé à un espace neuf sur le même plan après changement de taille du squelette. Il passe sur le candidat. Une édition temporaire indépendante qui omet l'effacement des poids échoue sur la comparaison binaire, code 1.

### Instrumentation mémoire et comportement indéfini

Apple Clang 21, -O1, -fsanitize=address,undefined, -fno-sanitize-recover=all, -fno-omit-frame-pointer. Les bibliothèques et le lecteur instrumentés portent la révision du candidat. Les filtres ciblés d'animation, de pose, de pose dessinée et de recul de l'arme donnent 33 tests distincts réussis sans diagnostic. Les huit tests de glissade sur données retail passent également sans diagnostic avec ME_VM_ORIGINAL=1.

**Le critère global de zéro erreur n'est pas satisfait.** Avec la VM par défaut, UBSan arrête les deux fenêtres et le test de glissade sur une écriture désalignée de DecodedParm dans Vm::decode_as<4>. Sur cet hôte, le pointeur obtenu juste après DecodedScript nécessite un alignement de 8 octets (src/core/vm_decoded.h, lignes 99–118 et src/core/vm_decoded.cpp, ligne 1161). Le même diagnostic est reproductible dans les deux fenêtres sur la base, en instrumentant son unité vm_decoded.cpp avec UBSan. Une tentative de mêler ASan sur cette seule unité à une bibliothèque non instrumentée a produit une erreur de conteneur avant ce point. Ce montage mixte a été écarté du diagnostic. Le code de la VM est inchangé.

Avec l'interpréteur de référence ME_VM_ORIGINAL=1, le lecteur entièrement instrumenté termine les deux fenêtres de 900 ticks sans diagnostic ASan ou UBSan. La comparaison avec le candidat Release en VM normale retrouve les 900 ticks, les fichiers de mouvement et d'état et les empreintes finales `0c046dd4a8f77502` et `88d0da2e08bee17b` respectivement.

Sur ce Mac, le runtime Apple refuse ASAN_OPTIONS=detect_leaks=1 avec « detect_leaks is not supported on this platform ». Les passes ASan sont donc réalisées avec detect_leaks=0. En complément, /usr/bin/leaks --atExit ne relève aucune fuite sur les filtres pose_plan_, animtree_ et drawn_poses. Sur les fenêtres Release normales, l'outil relève les mêmes groupes dans amr::str_set sur les deux versions, 548 allocations pour 26 528 octets à Mall et 247 pour 11 920 octets à Factory. Il avertit que la consultation du contenu de la mémoire des processus est restreinte. Ce relevé ne certifie pas LeakSanitizer. Aucun correctif hors animation et pose.

## MEASURED · ARMv7 hors ligne

VitaSDK GCC 15.2.0, CMake Release via tools/deploy/release.run, Ninja -j2, cible Cortex-A9, tas configuré à 272 Mio. ELF32 ARM v7-A EABI5 hard-float, VPK validé par unzip -tq. Révision du candidat identique entre hôte et cible. Les avertissements de compilation incluent des conversions par memcpy et un initialiseur incomplet déjà présents sur la base. L'éditeur de liens signale sur les deux versions l'absence de .note.GNU-stack dans crtn.o.

| Mesure (octets) | Base | Candidat | Delta |
| --- | ---: | ---: | ---: |
| .text | 7 702 868 | 7 701 352 | −1 516 |
| .rodata | 501 120 | 501 120 | 0 |
| .data | 5 466 | 5 466 | 0 |
| .bss | 503 824 | 503 824 | 0 |
| me_tick_anim_nodes | 9 224 | 8 398 | −826 |
| evaluate_pose | 9 446 | 8 992 | −454 |

Mesures avec arm-vita-eabi-size -A et arm-vita-eabi-nm -C -S --size-sort. Zéro symbole WaveOut sur les deux ELF. Le fichier render.cpp.obj est identique (SHA-256 `6ce3a8135c71dd08b82f0acc006f9e52f1b0b2a9b9757a812e2c6ef8abcefc37`). Les 357 cibles directes de relocalisation d'appel ou de saut de Renderer::draw_frame et de ses fonctions intégrées sont identiques et dans le même ordre. Aucun ajout d'allocation, fopen ou fclose. Des appels d'allocation existent déjà dans cet objet. Ce contrôle statique ne compte pas les appels indirects exécutés sur une console. Le test tests/test_post_waits.py passe sur les objets ARM.

## SP06 · Audit visuel en lecture seule

L'examen porte sur les 52 cartes retail SP06, les graphes de matériaux, les maillages LOD0, les lumières précalculées et la scène hôte recuite. Les exports ciblés concordent avec la copie de campagne. Aucun témoin PC local n'associe les libellés de la session à une caméra précise. Aucun réglage visuel n'a changé.

### c6w-sky

Le bleu du zénith est bien présent dans les données PC. Dans Factory_p, le composant 2391 utilise le maillage 2385 (4 253 sommets et 8 280 triangles) et le matériau non éclairé 1170, M_Skydome_Sunset_SP04. Le graphe émissif multiplie les couleurs des sommets par (1,3 / 1 / 1). Les deux textures Sunset ne participent pas à cette sortie. Au sommet, le triplet brut (3 / 87 / 131) donne environ (0,01529 / 0,34118 / 0,51373) après cette opération. Pour 137 des 258 destinations de course de factory.route, la verticale rencontre exactement ce triplet brut. Sur l'ensemble, B reste à 131, R va de 3 à 6,044 et G de 87 à 88,168. Cette projection ignore les obstacles et le post-traitement.

La scène E0 recuite signale bien « graph vertex-emission ». Le cuiseur conserve le gradient par deux rampes RG et B (tools/me_sp01_cook.cpp, lignes 1324 et 1605). Le test du même matériau dans Subway ne mesure pas Factory.

Le brouillard actif par défaut de Factory_Ext_Lgts (6) commence à 12 000, hauteur 18 373,37 et densité 0,00002. Le calcul vertical à Z = 2 797 laisse 77,53 % de lumière à profondeur maximale. S'y ajoute une brume solaire chaude de multiplicateur 0,2 dans Factory_p (3850). Les options height_fog, sun_haze et le chemin de post-traitement de la session restent inconnus. Le bleu a donc une origine documentée. Sa saturation finale reste à mesurer à caméra et options communes.

### c6w-2

Factory_Ren après factory_renovafterCS est un emplacement plausible. Le rapprochement avec la pièce signalée demeure hypothétique. Le volume 5736 contient les dix premières destinations de course. Ses bornes monde, pivot appliqué, sont X [23 040, 25 728], Y [−1 920, 752] et Z [0, 4 272].

| Réglage | Monde | Volume 5736 |
| --- | ---: | ---: |
| Exposition basse | 0,60 | 0,85 |
| Exposition haute | 0,70 | 1,65 |
| Multiplicateur manuel | 0,99 | 1,00 |

MEASURED sur la route complète de référence. Un évaluateur indépendant MePostVolumeEvaluator reçoit la position de l'œil, un pas de 1/30 s et une luminance constante de 0,25. Les 313 observations des ticks 30 à 342 donnent les trois réglages du volume. La transition commence du tick 342 au tick 343 quand X passe de 23 042,74 à 23 025,72. Le test confirme la sélection du volume à cet endroit. La luminance imposée ne permet aucune conclusion sur le gain réel à l'écran.

Sur 279 composants statiques, 156 ont un atlas de lumière, 121 un éclairage par sommet et 2 aucun enregistrement LOD. Huit fenêtres à X = 23 056 utilisent deux variantes translucides non éclairées de M_Light_FactoryFakeWindowBloom_01. Sur 24 sommets vitrés par fenêtre, la luminance moyenne directionnelle décodée avant matériau et exposition va de 0,135 à 0,205 en haut et de 0,826 à 1,673 en bas.

Une différence de représentation est vérifiable. Les deux variantes portent le diagnostic « still-picture » dans le relevé des matériaux de la scène E0. Leur opacité dépend de ScreenPosition.B × 0,0003. En mode fixe, tools/me_diffuse_material.h ligne 693 remplace B par la distance choisie moins dix, soit un terme de 0 ou 0,297 pour les distances 10 et 1 000 avant saturation. La variante du haut multiplie aussi le terme borné par quatre dans l'émission. Cette simplification peut modifier l'aspect de la fenêtre. Elle ne démontre pas la cause de l'obscurité de la pièce.

Pour trancher les deux observations il manque une paire de relevés PC et console avec la même position d'œil, la même orientation et le même champ de vision, les options de rendu, le volume, la luminance, le gain adapté et les valeurs des pixels avant et après post-traitement.
