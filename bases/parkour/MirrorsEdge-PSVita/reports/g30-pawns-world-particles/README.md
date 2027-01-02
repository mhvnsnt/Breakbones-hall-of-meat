# g30 nº 7 — Coût des pawns, du monde et des particules

**MEASURED sur Apple M5, macOS, Release.** Référence `51c39bbe0a587f859f271a59dc2e72e3ff39694f`.
Les chiffres mesurent les instructions du thread de simulation. Les 6,1 ms du cadrage Vita ne sont pas
une mesure de ce travail. Aucun accès à la console. Décision d’intégration réservée à Opus 5.6 Medium.

## Instructions exclusives par tick

Trois exécutions par version et par point de départ. Chaque fenêtre couvre 900 ticks à 30 Hz,
chargement initial du niveau hors compteur. Moyennes sur les 2 700 ticks, arrondies après calcul.
La somme couvre les trois postes. Un nombre négatif indique une baisse.

| Combat | Ticks par version | Pawn | Monde | Particules | Somme |
|---|---:|---:|---:|---:|---:|
| Mall_Ambush | 2700 | 426511 → 393969 (-7,63 %) | 195028 → 184224 (-5,54 %) | 116648 → 112984 (-3,14 %) | 738187 → 691177 (-6,37 %) |
| After_Ambush | 2700 | 412221 → 383538 (-6,96 %) | 181163 → 169800 (-6,27 %) | 87785 → 83884 (-4,44 %) | 681168 → 637222 (-6,45 %) |
| factory_sniper | 2700 | 219156 → 209939 (-4,21 %) | 85088 → 83153 (-2,27 %) | 169152 → 159903 (-5,47 %) | 473396 → 452994 (-4,31 %) |

### Contrôle dans le déroulement complet

Une exécution par version. Sélection sur le champ `checkpoint` du parcours, y compris les transitions.
Le contexte et le nombre d’acteurs peuvent différer de ceux d’un démarrage direct.

| Combat | Ticks par version | Pawn | Monde | Particules | Somme |
|---|---:|---:|---:|---:|---:|
| Mall_Ambush | 980 | 428339 → 396120 (-7,52 %) | 204998 → 192042 (-6,32 %) | 129751 → 124974 (-3,68 %) | 763087 → 713136 (-6,55 %) |
| After_Ambush | 2802 | 445623 → 402466 (-9,68 %) | 204722 → 191751 (-6,34 %) | 110673 → 105646 (-4,54 %) | 761018 → 699864 (-8,04 %) |
| factory_sniper | 1169 | 241502 → 230520 (-4,55 %) | 85104 → 84499 (-0,71 %) | 177342 → 167547 (-5,52 %) | 503948 → 482567 (-4,24 %) |

## Où passent les instructions

Mesure supplémentaire sur la référence, avec des sondes locales autour des blocs et soustraction
des zones filles. Ces sondes modifient le coût du code. Les lignes ci-dessous servent à localiser
le travail et ne s’additionnent pas avec les chiffres du tableau principal.

| Bloc, instructions par tick | Mall_Ambush | After_Ambush | factory_sniper |
|---|---:|---:|---:|
| Pawn et contrôleurs, bloc des sous-pas hors zones filles | 405484 | 397361 | 202738 |
| Monde, événements | 44743 | 44822 | 21290 |
| Monde, états et temporisations | 57435 | 57979 | 22231 |
| Monde, bloc des sous-pas sans pawn | 22407 | 22970 | 8691 |
| Monde, rôles spéciaux après les sous-pas | 56910 | 44952 | 25013 |
| Particules, test d’éligibilité | 2305 | 2310 | 4329 |
| Particules, visibilité | 6513 | 5033 | 19427 |
| Particules, boucle des composants | 95370 | 80220 | 145386 |

- **Pawns.** En échantillonnant séparément la phase exclusive `RootPawn` sur les mêmes 900 ticks,
  `World::next_actor_of_class` représente 19,46 % de 5792 échantillons, 14,12 % de 5114 et
  7,56 % de 2342. Chaque avancée dans une liste triée refaisait une recherche binaire.
  Un seul indice atomique partagé suffit. Il est accepté uniquement si l’entrée précédente vaut le
  curseur moins un. Un départ à zéro reprend en tête. Sinon la recherche binaire reste la référence,
  y compris après un parcours imbriqué, une mutation ou un changement de monde. Aucun pointeur conservé.
- **Monde.** Le bloc des sous-pas était atteint 182188, 182000 et 69172 fois en dehors de
  `RootPawn`. Les acteurs sans rôle pawn n’y avaient aucun travail de simulation. Le test du rôle précède
  maintenant ce bloc. Les événements, états, temporisations, durée de vie et rôles suivants restent
  dans le même ordre. Le passage physique hors Mirror’s Edge conserve son emplacement.
- **Particules.** Un propriétaire éligible a déjà passé les contrôles de vie et de niveau visible.
  Les autres gardent leur contrôle explicite. Le décalage transformé est réutilisé à translation et
  rotations identiques bit à bit. Le passage par la translation absolue invalide ce calcul. La position
  du propriétaire et l’échelle sont relues à chaque pas. Même opération flottante et même ordre des
  commandes. Coût mémoire supplémentaire par enregistrement de deux `Vec3` et un booléen avant alignement.

La variante qui supprimait également une lecture du pawn du contrôleur et un appel spécifique à
un autre jeu a été écartée. Son gain sur les pawns n’était pas régulier. Aucun changement dans les
systèmes de collision, de streaming, de configuration, d’animation, de Kismet ou d’audio.

## Parité observée

| Parcours | Ticks | Monde final commun | Sortie des deux lecteurs |
|---|---:|---|---|
| Flight | 16382 | `e059bee6e80d630f` | 0, Plaza |
| Ch. 4 | 23131 | `38c8deb44a6fdedb` | 1, Train_Ride_End, zone 13 supplémentaire |
| Ch. 5 | 25621 | `8865c92243895c57` | 1, LastCP, zone 9 supplémentaire, zone 7 absente et 23833 ms d’arrêt |
| Ch. 6 | 19419 | `6bdc4119556efb2d` | 0, Pursuit_chase_end |
| Ch. 9 avec menus | 24301 | `75bdde49c74445e1` | 0, End_game |
| Ch. 9 sans menus | 24299 | `f316125132ebb015` | 1, End_game, une action résiduelle |

Les cinq parcours principaux cumulent 108854 ticks par version. Les sorties 1 existent déjà sur la référence.
Le chapitre 9 sans menus est un contrôle supplémentaire. Préfixes SHA-256 communs des fichiers comparés
intégralement, en hexadécimal sur 16 caractères.

| Parcours | Ticks | Caméras | États |
|---|---|---|---|
| Flight | `5254237e3d4a7441` | `5b51f4efa41546fb` | `3f9679e13adb8a63` |
| Ch. 4 | `a231b7d73adb2bef` | `d83bf93d81c60024` | `9d2c56ec719c7523` |
| Ch. 5 | `e46d01e0b4bfd678` | `86c6e67cbae5191e` | `5cfb2493f5f7a135` |
| Ch. 6 | `0d0b02d467574e01` | `89bbaecdb8bb913a` | `2e100151766b2849` |
| Ch. 9 avec menus | `a55131a5e2d550d9` | `f33523d3feb17cf7` | `40661e545808e8bc` |
| Ch. 9 sans menus | `23141e11bb9b0c4f` | `c17e7641d3c5609a` | `a06d763a39cc1d0d` |

Comparaison octet par octet des fichiers de ticks, de caméras et d’états. Les flottants de la caméra
sont écrits en hexadécimal avec position, angles entiers, FOV et FOV habituel. Le CSV des ticks garde
neuf chiffres significatifs pour les flottants. Comparaison par tick du numéro de frame, de la zone,
du checkpoint, des pas VM, du nombre d’acteurs, de l’empreinte physique et de celle des `LastRenderTime`.
L’empreinte de toutes les propriétés est relevée tous les 1000 ticks et le monde complet en fin de parcours.
Cette vérification ne lit pas chaque octet de mémoire à chaque tick. Les durées et les compteurs
d’instructions sont exclus de la comparaison logique.

Contrôle séparé sur les trois fenêtres avec `ME_CHECK_PARTICLE_ORDER=1`. Une construction de la liste
par fenêtre, 57703, 57603 et 108600 groupes, zéro différence d’ordre. Les 901 relevés par fenêtre
(incluant le relevé final) coïncident pour l’empreinte de cycle de vie, les identifiants, les actions,
les données de pose et les paramètres des 139947 commandes `Step`, ainsi que les 190 valeurs de `Show`.

## Méthode de mesure

- Lecteur hôte `me_auto_player`, `ME_GC=indexed`, `ME_ROUTE_TICKS=1`, `ME_ROUTE_STATE_HASH=1000`,
  `ME_ROUTE_COST=1` et effets cuits par `me_cook_particles`. Paquets UPK locaux et scènes du jeu.
  Route Flight du dépôt. Pour les chapitres 4, 5, 6 et 9, routes de `chapter_play.patient`, graines
  1, 1, 2 et 1, `AMR_STREAM_UNITS=8192`, fichiers `console-stream` correspondants. Menus activés
  pour la fin du chapitre 9. Pour chaque fenêtre, préfixer la route par `window <checkpoint> 30`.
- Instrumentation temporaire identique des deux lecteurs. Utiliser `thread_selfcounts` via
  `me_route_cost.cpp`, coût de lecture calibré sur 2000 paires. Exporter `RootTick::own` pour
  `RootPawn`, `RootWorld` et `RootParticle`. À la sortie de `RootStreaming` imbriqué dans le monde,
  remplacer dans la soustraction les nanosecondes de streaming par le delta d’instructions mesuré aux
  deux frontières. L’échantillonnage de la pile et l’audit des commandes sont des passes distinctes.
  Aucune sonde supplémentaire dans le code livré.

## Vérifications

### Identité des données

- Le lecteur hôte du candidat est construit en mode privé avec `ME_TRIAL_REVISION` égal à la
  révision de référence `c3455b79…`. Les replays chargent les paquets UPK sans AMB1. Le binaire
  ARM et les sorties des cookers utilisent la nouvelle révision normale `fe9c1377…`.
- Régénération indépendante de SP00, Edge et des zones Flight présentes dans le stage local avec
  les deux versions des outils. `trial_cook.recook` et `trial_cook.compare` confirment 254 contenus
  AMB1, 175 fichiers ALC et 10 index égaux après le contrôle prescrit des révisions, CRC et signatures.
  La comparaison de chacune de ces deux sorties avec l’ancien stage local `c9344bb5…` refuse
  `plain/Core.amb`. Une régénération complète est nécessaire avant toute utilisation de ce stage.
- Comparaison supplémentaire du jeu de données des cinq parcours avec les sorties du nouveau cooker.
  Sur 69 ensembles (9, 23, 13, 10 et 14), 1043 ALC et les fichiers de niveaux sont identiques octet
  par octet. Les 69 index ont les mêmes lignes après vérification de leur signature. Les trois fenêtres
  rejouées sur ces sorties ont les mêmes traces et mondes finaux. Aucune donnée ni capture dans le dépôt.

### Tests

- `amr_unit_tests me_` sans variables privées, même liste de statuts avant et après sur 1196 cas.
  476 réussites, 719 cas ignorés, un partiel (`me_loose_prop_waits_for_its_switch`), zéro échec.
  Les cas ignorés et partiels restent hors preuve.
- Avec les données locales, 15 cas ciblés réussis des deux côtés sans saut. Sept cas SP01
  (patrouille, visée, création et réutilisation des bots, sous-pas, ciblage, suivi du regard),
  deux cas `me_flight_particle_` et six cas `me_captions_`. Le cas distinct
  `actor_collision_append_preserves_class_cursor_and_idle_lifespan` réussit sur le candidat.
  L’essai initial de la suite privée entière sur la référence a signalé un échec d’arbitrage
  des sous-titres puis s’est interrompu sur une copie d’index manquant. L’index local a été
  rétabli et le groupe des sous-titres a été rejoué isolément. La suite privée complète reste non validée.
- Les nouveaux contrôles alternent les recherches de classe, ajoutent et détruisent des pawns,
  puis vérifient chaque position de départ. Le test visuel couvre changement de translation,
  translation absolue puis relative, rotation absolue, déplacement du propriétaire et masquage
  sans pas de simulation. Le paquet ME n’expose pas `bTickIsDisabled`. Le test utilise `bStatic`
  et vérifie explicitement que le propriétaire visible ne reçoit aucun tick.
- 11 cas sans saut ni diagnostic sous ASan et UBSan puis, séparément, sous LeakSanitizer.
  Filtres `world_class_cursor`, `world_tick_runs_actor`, `world_static_tick_`,
  `streamed_chains_read_the_footer`, `particle_life_visual_axes`, `particle_life_rewind` et
  `particle_order_`. Un premier lien mélangeant objets instrumentés et ordinaires signalait des
  dépassements dans les vecteurs pendant le chargement. La vérification finale recompile
  `amr_core`, `amr_skin` et les trois unités de test avec `-O0 -fsanitize=address,undefined`,
  sans récupération et avec `detect_container_overflow=1`. Le contrôle séparé charge
  le runtime LLVM LSan macOS dans le binaire Release, avec vérification à la sortie et code
  d’échec 23.

### ARMv7 et registre

- VitaSDK GCC 15.2.0, CMake Release, `ME_VITA=ON`, `ME_AUTO_PLAYER=ON`, tas de 272 Mio,
  `ME_TRIAL=0`. Compilation locale par `tools/deploy/release.py` via son lanceur `run`.
  ELF ARM EABI5 32 bits lié statiquement, intégrité du VPK vérifiée par `unzip -tq`.
- `arm-vita-eabi-size -A` donne pour la section `.text` **7787748 → 7788126 octets (+378)**.
  Le désassemblage du parcours de classe ne montre ni appel à un auxiliaire atomique ni instruction
  `dmb`, `ldrex` ou `strex`. Zéro symbole WaveOut dans `arm-vita-eabi-nm -a`.
- `render.cpp.obj` est identique octet par octet. Aucun nouveau site direct d’allocation,
  `fopen` ou `fclose` dans `Render()`. Contrôle statique, sans comptage dynamique sur console.
- `python3 tools/engine_register.py --check 51c39bbe` renvoie 0 pour 670 entrées.
- Compilations limitées à deux tâches. Espace libre sur la racine avant la création du worktree
  et juste après, 32 Gio. Après suppression des fichiers temporaires, 34 Gio.
