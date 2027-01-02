# Menu 3D et films — audit v0.0.4

**Décision** — conserver `ux0:data/MirrorsEdge/real_menus.flag` facultatif et absent par défaut.
Identifiant `MEDGE0001`. Zéro passe Vita dans cet audit. Les mentions « OK » portent sur les vérifications hôte indiquées.
Les mesures de la console, la parité avec une capture PC synchronisée et le pic mémoire du Mall restent ouverts.

## Écrans

| Étape | État | Périmètre et limites |
|---|---|---|
| Démarrage et `StartupMovie` | LU · À prouver sur Vita | Au lancement normal avec le flag, après le contrôle de mise à jour. Pas de saut prévu. Les démarrages directs passent outre. Film absent ou refusé → journal et poursuite. |
| Titre, ville et `TdMainMenu` | MESURÉ · OK hôte | Carte et scripts du jeu, caméra Matinee, focus et navigation. Sans ville ou avec `no_city.flag`, fond simple. Un échec du titre ramène aux menus du port pour la session. |
| Inactivité | MESURÉ · OK logique | `attract_movie` après 90 s, fin ou interruption, retour au titre. Chronologie simulée. La ville peut rester en mémoire pendant le film. |
| Nouvelle partie | MESURÉ · OK hôte | Départ SP00, premières images de simulation, pause du tutoriel et retour. Déclenchement de `scene_01` vérifié avec une table de durées. |
| Continuer | Corrigé · OK hôte | Reprise réelle du prologue. L’outil lit aussi la table de campagne et émet les ordres SP05 et SP09. Vérification du chapitre absent et de la sauvegarde conservée. |
| Chapitres et points de départ | MESURÉ · OK pour les ordres | 11 entrées pour SP00 à SP09, car SP01 a deux cartes. Test avec une progression SP09. Le mode hôte `whole` exécute seulement SP00 et SP01a. |
| Options et commandes | MESURÉ · OK navigation | Ouverture et retour des pages manette, vidéo, audio, commandes PS3 et jeu. Volume appliqué, annulé ou conservé. Vérifier les effets de chaque réglage, les glyphes et le remappage sur console. |
| Langue, 30/60, Check for Updates | Corrigé · Manquant dans le menu du jeu | Maintenir **L + R au lancement** pour accéder aux options du port pour cette session, sans toucher au flag. Le choix de langue et le contrôle de mise à jour survivent à un changement de volume sans `profile.sav`. Le raccourci intervient après le contrôle de mise à jour. |
| Pause | MESURÉ · OK hôte | Start relâché, gel et reprise, options, retour, confirmation de sortie. Pause simple si moins de 3 Mio disponibles. |
| Chargements | LU · À prouver sur Vita | `LoadingSimple`, puis `LoadingFaith01..03` selon les données. Fichiers `.film` BC1/LZ4 et fil distinct, indépendants de `sceAvPlayer`. `loading_films_off.flag` les coupe séparément. Textes et composition testés. |
| Histoire | Corrigé · À prouver sur Vita | Choix de la langue dans l’outil hôte, vérification des MP4 et fermeture du pilote. Fichiers vidéo du joueur absents localement. Aucune mesure du décodage, du son ou de la synchronisation sur Vita. |
| Fin et générique | MESURÉ · OK logique | `TdCredits`, attente, interruption et ordre de retour au titre par scénario de fin simulé. Fin jouée de SP09 à confirmer. |
| Extras et services en ligne | LU · Manquant | La recette ne livre pas `TdMainMenu_Images`. `MakingOf` est listé parmi les films que le joueur peut interrompre mais le convertisseur ne le sélectionne pas. Le parcours de course hors connexion ne valide aucun service en ligne. |

**LU** — Dans `src/vita/me_main.cpp`, le titre et les chapitres partagent le choix des menus. Le pad fournit
les fronts et l’état aux scripts de `src/core/me_menus.cpp`. Croix et Rond correspondent à A et B, la croix directionnelle au D-pad.
Les pages sont construites par `src/core/ui/`. La sauvegarde en ligne locale de `data_online.cpp` réécrit les deux réglages du port.
Des traces `Accessed None` subsistent notamment dans la logique en ligne hors connexion.

**LU** — `tools/user_setup/recipe.py` produit le paquet `menus.meup` avec `me_cook_menus`, le HUD avec
`me_cook_ui`, la ville et la collision séparément. `me_cook_films.py` prépare les MP4 puis la recette convertit
les chargements en `.film`. Les outils `src/host/amr_ui*` et `amr_uipreview.py` utilisent le format AUI1.
Les prévisualisations du menu UE3 passent par `me_menus_play`.

### Table de campagne et films

**MESURÉ** — En 960 × 544, les 11 ordres de sélection correspondent à la table de `me_chapter_table.py`.
Le tutoriel démarre sans paramètre de checkpoint. La casse du nom de SP08 est ignorée dans la comparaison.
**LU** — La dernière colonne vient de `[LoadMovies]` et s’applique uniquement si l’ordre comporte `PlayCutSceneMovie`.
Continuer à un checkpoint ne rejoue pas le film.

| Entrée | Carte | Départ demandé | Film |
|---|---|---|---|
| SP00 | Tutorial_p | tutoriel | scene_01 |
| SP01a | Edge_p | Edge_Start | aucune entrée dédiée |
| SP01b | Escape_p | Start | scene_02 |
| SP02 | Stormdrain_p | Canals | scene_04 |
| SP03 | Cranes_p | SP03_Start | scene_06 |
| SP04 | Subway_p | Start_Point_subway | scene_07 |
| SP05 | Mall_p | LevelStart | scene_09 |
| SP06 | Factory_p | Start_point | scene_10 |
| SP07 | Boat_p | Start | scene_11 |
| SP08 | Convoy_p | Kates_convoy | scene_12 |
| SP09 | Scraper_p | Scraper_Start | scene_13 |

**SUSPECT** — L’extraction signale deux niveaux sans descripteur ou entrée WorldInfo pour SP04 et sept pour SP05,
plus `R2beforevent` sans niveau. Vérifier les montages et les points de reprise. Ces avertissements seuls ne prouvent pas un échec.
La sélection de chapitre demande aussi les paquets et voix installés sur la carte.

## Coûts et restitution

- **LU** — 14,7 s sur g27 est la référence communiquée, sans trace source disponible ici. Le tas newlib configuré à 272 Mio couvre le programme entier.
- **MESURÉ** — Cinq paires alternées sur Mac, même titre recuit et 19/19 AMB1. Médiane de la somme des phases
  `config_us/open_us/link_us/inst_us/start_us` de 1,379 s avec `menus/alc3.sources` valide contre 6,323 s sans cet index.
  La médiane de `start_us` passe de 5,281 à 0,365 s. Machine en charge. La recette crée déjà l’index.
  Contrôler sa validité avant toute optimisation. Ces phases excluent le film et la présentation GPU.
- **MESURÉ** — Sur cinq processus hôte vers SP05, médianes de `malloc_zone_statistics` en octets, arrondies en Mo décimaux.
  Avant titre 0,20 Mo, menu 116,75 Mo, choix du checkpoint 117,29 Mo, après destruction du titre 6,46 Mo.
  Le processus conserve donc environ 6,26 Mo au-dessus du départ. Le contexte UI est détaché. Aucune ville GXM, banque audio ou carte Mall dans cette mesure.
- **MESURÉ** — Cinq cycles titre → SP01a → pause → options → titre dans un même processus hôte.
  Au titre, 116 596 144 octets au départ, 117 268 288 après le premier retour et 117 335 824 après le cinquième.
  En SP01a, +76 048 octets du premier au cinquième passage. Sur 50 ouvertures de pause/options en 960 × 544,
  +163 440 octets entre les visites 6 et 50, soit 3 715 octets par visite. Origine de la croissance à isoler.
- **CALCULÉ** — Ville recuite avec 93 152 triangles, 45 appels de dessin et 11 textures. Estimation statique du cooker
  de 18 350 080 octets (17,5 Mio) de CDRAM pour sommets, indices et textures. L’alternative de 13,5 Mio avec sommets en USER
  ne s’ajoute pas à ce total. `TitleCity::open` demande les deux tampons en CDRAM. Hors contexte, LOD actifs, cibles et post-traitement.
- **MESURÉ** — Les quatre listes UI simulées utilisent chacune 524 288 octets de textures vidéo et 122 880 octets de sommets.
  Zéro rectangle omis. Dans l’ordre principal, chapitres, options, pause, 10/11/8/9 appels et 230/148/164/141 rectangles.
  Par rapport à la règle de rastérisation hôte, 0,236 / 0,114 / 0,282 / 0,114 % dépassent 4 sur 255. Maximum 75,7.
  Aucune comparaison avec un framebuffer PC ou GXM. Les PNG utilisent les caméras du jeu, des fonds rendus hors ligne et le voile de pause.
- **CALCULÉ** — Une image NV12 de 960 × 544 occupe 783 360 octets. Trois images demandées représentent 2 350 080 octets.
  Si le lecteur alloue trois blocs séparés arrondis à 256 Kio plus un bloc pour le quadrilatère, cela donne 2,5 Mio.
  Hors allocations internes, sous-titres, cibles et module système. Avec son, pile de 16 Kio et deux tampons stéréo totalisant 8 Kio.
  Les pics CDRAM et USER réels restent inconnus.
- **LU** — Sortie de titre, arrêt du son du monde, attente du GPU, détachement vidéo, fermeture de l’UI et destruction du rendu et de la ville.
  Un chapitre peut être monté avant le film d’histoire. Le film autonome finit et son rendu est arrêté avant la simulation du chapitre.
  Une image de chargement peut survivre jusqu’au rendu suivant (2 088 960 octets RGBA avant alignement), ainsi que la sortie audio partagée.
  **Aucune garantie de restitution complète avant le Mall.**
- **SUSPECT** — Le film de chargement peut concurrencer les lectures de la carte et déchirer l’image en cours d’affichage.
  Il remplit les 544 lignes au lieu de laisser la barre de deux lignes du PC. Le texte de chargement reste pendant le film d’histoire
  car la simulation du chapitre commence ensuite. Voir [les écarts de chargement](engine/rule-films-while-loading.md).
  Un refus de fermeture du lecteur ou un bloc dont la libération échoue est à traiter comme une erreur, même si les autres compteurs sont nuls.

## Régressions et mesures reproductibles

**MESURÉ** — 52 cas unitaires ciblés dont 5 UI, 17 sauvegarde, 3 disposition des fils et 2 mise à jour.
43 tests de menus, 18 de mise à jour, 43 de vidéo, mémoire et complétude, 28 de préparation utilisateur.
Ces groupes passent sans saut. Neuf mutations de mise à jour et six du pilote vidéo sont détectées.
`gate.py proofs` donne zéro rouge sur neuf configurations, avec 32 verts et 67 gris pour le jeu principal,
32 verts et 63 gris pour chacune des huit autres. Les gris ne valident pas la parité.

**MESURÉ** — Compilation Release VitaSDK GCC 15.2.0 ARMv7-A, contraction flottante désactivée.
Zéro instruction de multiplication-addition fusionnée et zéro référence à la sortie audio Windows dans le jeu et l’updater.
VPK vérifié, `ATTRIBUTE2=12`, version de base `00.03` conservée pour l’essai local.
En-têtes hôte et Vita identiques, `AMR_COLLISION_REVISION` inchangée
`b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71`.

- `build/amr_unit_tests --no-skip` avec chaque filtre `me_ui`, `me_save`, `thread_layout`, `me_updater`.
  Donner les données privées et les images de collision de même révision. `tests/test_me_menus_play.py` indique ses quatre variables de lancement.
  Pour mesurer le titre seul, fournir `ME_CHAPTER_TABLE`, `ME_VITA_VIEW=1`, `ME_TITLE_HEAP=1` et les étapes `heap` aux points voulus.
- `tests/tool/test_me_film_gxm.py` compile le pilote réel avec une simulation des appels SDK.
  Elle refuse un arrêt avant la fin des deux consommateurs, une attente sur un fil jamais lancé, un fil pour une piste muette,
  un bloc perdu annoncé comme restitué ou oublié au film suivant. Le test couvre aussi délai de première image, double fermeture et bloc orphelin.
- `tests/tool/test_me_cook_films.py` vérifie le cache et le remplacement seulement après validation du flux temporaire.
  Essai FFmpeg indépendant avec images synthétiques, piste muette ou absence de son, MP4 tronqué avec en-tête intact, puis seconde passe sans réencodage.
  Le contrôle des paquets ne valide ni le contenu des images ni l’identité de la source.
- `me_films_of_the_player_have_every_chapter` reste **SKIP** hors des quatre filtres, faute de films originaux ou de table privée issue de leur conversion.
  Les chronologies simulées ne remplacent pas ce test.

## Checklist Console Vita avant activation par défaut

1. Via `tools/deploy` uniquement, vérifier le reçu, la révision, les 19 AMB1, l’index ALC3, la ville, le paquet UI, les voix et la liste des films.
   Faire passer le cas privé des films. Comparer au moins cinq démarrages à froid par variante sur le même trajet avec `tools/frame_probe.py`.
   Distinguer vidéo initiale, `real_title_ms`, `title_city_ms`, lectures VSC/VSL, textures, transfert et première image interactive.
2. Sans flag, avec flag, avec L + R, puis sans ville. Vérifier le retour au menu du port, la langue, la mise à jour activée et désactivée,
   le volume, la luminosité, les commandes, les bords à 960 × 544 et les libellés longs. Comparer positions, focus et entrées à des captures PC synchronisées.
3. Vérifier nouvelle partie, sauvegarde et reprise, chaque ligne du tableau, un chapitre absent, le tutoriel, la pause, puis SP09 jusqu’au générique et au retour.
   Répéter les boucles de menu et contrôler les trames longues et la croissance du tas.
4. Tester démarrage, attente, chargements avec et sans `loading_films_off.flag`, scènes finies ou interrompues, langue de repli, sous-titres et synchronisation.
   Start, Select, Croix et Rond ne doivent interrompre qu’au relâchement autorisé. Vérifier le bleu, les bandes grises et la conversion NV12 à deux plans.
   Le délai de première image est de 3 s après initialisation. La fin dépend de l’état du lecteur.
5. Pour le Mall, comparer démarrage direct, sélection et progression depuis SP04 sur plusieurs passages.
   Relever `user_free`, `cdram_free`, `phycont_free`, `heap_used` et la fragmentation avant le rendu du titre, à `title_city=before/open/released`,
   à `film: closed`, `film renderer released`, `Booting` et au premier changement de zone. Exiger `main_left=0 video_left=0 free_rc=0x00000000`,
   aucun échec de fermeture, aucune dérive inexpliquée et assez de mémoire contiguë. Ces compteurs ne couvrent que les allocations du pilote.
   Garder le flag tant que les mesures de la console et le passage du propriétaire manquent.
