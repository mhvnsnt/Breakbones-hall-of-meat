# g30 nº 9 — Ordre des commandes GXM et mémoire des temporisateurs

**MEASURED sur Mac, Release arm64.** Référence locale `d27d32d96a042576b30d68ec3e7970e335435326`.
Aucun accès à la Vita. Les 29–31 ms et le pic de 33,6 ms proviennent du cadrage initial.
Les essais hôte ne mesurent ni le pilote GXM ni la durée d’exécution du GPU.
Les commandes et les pixels logiciels concordent sur 360 vues. Le temps CPU baisse dans
trois scènes et augmente de 3,70 % sur Avenue. Les cinq comparaisons de jeu concordent,
y compris les deux sorties en échec déjà présentes dans le témoin.

## Mémoire des temporisateurs

`Vm::call` reçoit le bloc de l’appelant et lui laisse les propriétés de la fonction.
`World::update_timers` créait un `ParmBuf` par déclenchement puis rendait sa mémoire brute
sans détruire les propriétés propriétaires. Un `ScriptArray` local perdait alors le pointeur
vers les octets alloués ou agrandis par `str_set`. La perte se produisait pendant le jeu,
dès le retour de la fonction. Les trois autres utilisateurs du même bloc appelaient déjà
`prop_destroy` après la lecture des résultats.

Le bloc connaît désormais la fonction et détruit ses champs propriétaires à la fin de sa portée,
avant la libération du stockage local ou du vecteur. Le destructeur couvre les sorties anticipées,
les exceptions et chaque tour d’un rattrapage de plusieurs appels. Il ne modifie ni les blocs
prêtés à la VM par d’autres appelants ni la représentation des chaînes.

Le test `me_timer_releases_string_locals` emploie trois déclenchements au même tick,
agrandit chaque chaîne et lève une erreur contrôlée au deuxième appel. Il vérifie le nombre de
rappels, l’erreur et le reliquat de 0,125 s. La vérification de libération exige LSan.
Avec le test seul sur g28, LSan sort avec le code 23 et 384 octets perdus en trois blocs.
Après correction, le même test sort avec le code 0 et la vérification des fuites active.

Sur Flight, profil sans coût ni capture, `ME_GC=indexed ME_ROUTE_STATE_HASH=1000`,
départ normal, 16 351 ticks jusqu’à Plaza, monde final `f9e9e55d73c9b258`.
Les deux outils comptabilisent la mémoire différemment. Le premier chiffre demandé
vient de `/usr/bin/leaks --atExit --`. La pile de chaque famille pointe vers
`str_set → Vm::step_cold → Vm::run_body<4> → Vm::call → World::update_timers`.
Le second contrôle charge le runtime LLVM `libclang_rt.lsan_osx_dynamic.dylib` via
`DYLD_INSERT_LIBRARIES`, avec `LSAN_OPTIONS=verbosity=1:exitcode=23`, sans suppression.

| Outil, même parcours Flight | g28 | Candidat |
|---|---:|---:|
| Apple leaks | 220 944 octets, 4 583 blocs, sortie 1 | 0 octet, 0 bloc, sortie 0 |
| LLVM LeakSanitizer | 147 584 octets, 4 582 blocs, sortie 23 | aucune fuite signalée, sortie 0 |

Les quatre piles Apple regroupent 2 899, 1 654, 18 et 12 instances. L’outil indique dans les
deux cas que le processus limite la lecture de sa mémoire, mais fournit les piles et le total.
Les quatre traces d’état ont pour préfixe SHA-256 `7916a2b20c443e8d`. Les contrôles LLVM LSan
et ASan/UBSan sont des exécutions distinctes sur macOS.

### Deux erreurs UBSan indépendantes du temporisateur

Au démarrage normal de Flight, UBSan s’arrêtait avant le parcours. La même erreur apparaît
en remettant le fichier `world.cpp` de g28 dans le lecteur instrumenté. Le bloc de script
décodé commençait par un en-tête de 20 octets, puis `Vm::decode_as<4>` y copiait les paramètres
et les pointeurs des propriétés à détruire. Sur l’hôte 64 bits, ces éléments exigent 8 octets
d’alignement. Aligner l’en-tête sur `DecodedParm` le porte à 24 octets sur cet hôte.
Sur ARM 32 bits, l’alignement requis reste de 4 octets.

Une fois cet accès corrigé, UBSan a relevé un décalage à gauche de −30 dans `Operand<4>::store`.
Sur hôte 64 bits, une adresse antérieure à la base donne un nombre signé d’unités de huit octets.
La vérification et la lecture multiplient désormais ce nombre 32 bits par huit en largeur de
pointeur. Le produit tient dans les 64 bits. Sur Vita, le chemin direct reste inchangé.
Le test `vm_decoded_code_aligns_parameters_and_round_trips_negative_offsets` vérifie le placement
et le codage aller-retour d’une adresse huit octets avant la base.

## Soumission de la scène

Deux ordres sont connus avant le tri. Le classificateur parcourt les dessins par indice croissant
puis les instances de chaque dessin par indice de mouvement croissant. Les filtres ne changent
jamais cet ordre relatif. Départager deux clés identiques par ce couple reproduit donc exactement
le tri stable de g28, même si deux surfaces sont coplanaires. Le comparateur de la
transparence principale conserve le tri décroissant par distance et les deux mêmes critères
d’égalité. La vue secondaire utilise désormais ce comparateur. Les décalques à distance infinie
gardent leur place entre eux. Deux tests comparent chaque champ de chaque entrée au tri stable,
avec des clés 64 bits, des instances multiples et des distances égales.

L’espace pour chaque liste est réservé à la publication de la scène et après publication des
dessins des niveaux diffusés, avant la soumission par le propriétaire du rendu. Le calcul inclut
les copies multiples d’un corps. Chaque liste peut accueillir tous les dessins en cas de changement
de matériau. Les listes gardent leur capacité maximale, ce qui échange de la mémoire persistante
contre l’absence de temporaires de tri. Le masque et le classement du mode de qualification sont
réutilisés. La sélection du programme HSR renvoie le même pointeur sans constituer au préalable
la table des douze programmes historiques.

Aucun changement des tests de visibilité, de distance, du choix de LOD, des shaders, de la
résolution, des éclairages ou des particules. Aucun dessin ou changement d’état supprimé.
Les compteurs de commandes des deux versions doivent donc coïncider.

### Reproduire les mesures de soumission

Sur Mac arm64, construire la cible Release `amr_unit_tests` avec Ninja et conserver les objets.
Le dossier privé des journaux contient `base-parity-01b`, `base-parity-04`, `base-parity-05` et
`base-parity-06`, avec `play.tsv.cost.tsv` et `play.tsv.cameras.tsv` du témoin g28.
Le dossier privé des scènes contient les sous-dossiers `sp01b`, `sp04`, `sp05` et `sp06` avec
les zones, leurs VSC et VSL et le dossier de textures de chaque chapitre.

```sh
python3 reports/g30-gpu-gxm-strset/measure.py --build "$BUILD" --stages "$STAGES" --logs "$LOGS"
```

La sonde extrait les méthodes du rendu de g28 avec Git et celles de la version courante. Elle
assemble le classificateur et les boucles de soumission des matériaux opaques, masqués et
transparents, compilés avec Clang `-O3 -ffp-contract=off`. Pour chaque point de contrôle, elle
prend les 90 vues centrales de la zone la plus représentée. Les centres des dessins, les options
de `SceneLodStream`, la sélection et la publication des indices emploient les données locales.
Projection 960 × 544, HSR et demi-précision activés. Les instances sont visibles dans leur pose
cuite, sans remplacement dynamique de matériau. Les textures conservent leur indicateur sRGB.

Pour chaque vue, la sonde hache en SHA-256 les commandes dans leur ordre d’émission. Les adresses
sont remplacées par des identifiants de ressource ou des décalages dans les tampons. Le flux
inclut les bits des uniformes et les indices effectivement lus pour chaque dessin. Le contrôle
porte sur les 90 empreintes individuelles et chacun des compteurs. L’empreinte publiée par scène
est le SHA-256 des 90 empreintes binaires concaténées.

Les mesures suivantes réutilisent chaque vue 40 fois sans hachage. Dans chaque série, les quatre passages alternent
AB, BA, AB, BA. Chaque échantillon est la moyenne des 40 soumissions, préparation à chaud incluse,
puis on prend la médiane des 360 échantillons par scène et version. Les instructions et cycles
viennent de `thread_selfcounts` et le temps CPU du fil de `CLOCK_THREAD_CPUTIME_ID`. Le compteur
d’allocations intercepte `operator new` pendant la première soumission de chaque vue puis pendant
les répétitions. La réservation initiale au chargement est hors mesure.

La sonde remplace le pilote par des compteurs. Elle appelle `prepare_scene_order` sur la
liste publiée à chaque vue, comme sur le chemin des niveaux diffusés. Pour les zones sans
diffusion, le moteur réserve à la publication initiale de la scène. La sonde exclut la sélection du LOD des chronométrages,
les branches propres à `ME_VITA`, les autres passes, personnages, ombres, lampes dynamiques,
particules, interfaces, vues secondaires et post-traitement. L’égalité vérifiée concerne les
commandes observées. Ni le tampon de pixels de la console ni le temps GPU ne sont observables ici.

### Commandes observées

Chaque ligne donne les totaux de 90 vues. Les deux versions soumettent les mêmes 136 620
dessins par passage sur les quatre scènes. VP et FP comptent les sélections de programme,
Tex les liaisons de texture de fragment, VUB et FUB les réservations de tampon uniforme,
U les écritures d’uniformes, Flux les sélections de flux sommet et Cull les choix de mode de face.

| Scène | Zone | Ticks | Dessins | VP | FP | Tex | VUB | FUB | U | Flux | Cull |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| scaffolding_stat | E7 | 12655–12744 | 11152 | 492 | 1050 | 8916 | 7774 | 3116 | 17916 | 11152 | 360 |
| Mall_Ambush | E9 | 18989–19078 | 53165 | 1080 | 6881 | 38900 | 23433 | 15674 | 64231 | 53075 | 1756 |
| TO_arena | E5 | 11805–11894 | 7930 | 860 | 1215 | 5805 | 4192 | 2746 | 12244 | 7930 | 446 |
| Flight, Avenue | E7 | 14403–14492 | 64373 | 1023 | 7635 | 37856 | 33157 | 12210 | 72838 | 64373 | 498 |

| Scène | Opaques / masqués / transparents | Allocations 90 premières soumissions avant → après | Allocations 3 600 répétitions avant → après |
|---|---:|---:|---:|
| scaffolding_stat | 7330 / 906 / 2916 | 20 → 0 | 0 → 0 |
| Mall_Ambush | 37291 / 5770 / 10104 | 116 → 0 | 3600 → 0 |
| TO_arena | 6226 / 90 / 1614 | 15 → 0 | 0 → 0 |
| Flight, Avenue | 42435 / 4416 / 17522 | 117 → 0 | 3600 → 0 |

| Scène | SHA-256 commun |
|---|---|
| scaffolding_stat | `deae2a67af648952e47e884c79a986bea7ea0567bfb68b02da7d580d60beeefe` |
| Mall_Ambush | `03c5539bf8159c54c4f47fddc9afc56835dc2e896dbd097f8bf1c09b96191892` |
| TO_arena | `68667557c9420e25b4c3718f0c2014645cf78caee3391bbca3b4f8ea4c4b5cc7` |
| Flight, Avenue | `82ae18d896c0aea0ff763349e031f34dbe47e98f11aea66ca3d5fce8e87c5d92` |

Le candidat a aussi été vérifié en réservant les listes une seule fois après la publication
du LOD0 complet, avant la première caméra, sans nouvelle préparation entre les vues.
Les quatre empreintes de commandes restent identiques, avec zéro appel à `operator new`
dans les 360 soumissions initiales et leurs 14 400 répétitions.

### Pixels du rendu logiciel

Ajouter `--pixels` à la commande de mesure pour rejouer séparément les mêmes 90 vues par
scène, une fois par version. La sonde passe les trois listes de chaque version dans leur
ordre de soumission, avec les indices publiés par le LOD, à `render_view` de
`src/host/amr_meshes.cpp`. La copie temporaire de cette fonction omet son propre tri des
transparences et écrit le RGBA brut après traitement de couleur. Elle refuse toute vue
sans pixel couvert. Chaque processus utilise les mêmes textures décodées et poses cuites.

Les 360 paires d’images 960 × 544 sont identiques octet pour octet, soit 188 006 400 pixels
comparés. L’empreinte porte sur les 90 tampons RGBA concaténés dans l’ordre des ticks.
Ce contrôle teste l’effet du tri avec le rastériseur logiciel. Les shaders GXM, les passes
exclues et le tampon final de la Vita ne sont pas couverts.

| Scène | SHA-256 RGBA commun |
|---|---|
| scaffolding_stat | `11e19669e5b1d198ede997de25a1047d129980cbef58ab9f34c641ceffd14c0d` |
| Mall_Ambush | `ea8680a01e273e5ae27fdce0e9118252f86656ddf782eaf951ea27363366edf4` |
| TO_arena | `8e5cd5bf816760acc67137114452e79a298a4bafc14785c3b3783faa064c4458` |
| Avenue | `dc3126fbd65253a9cd1fcf57c3626f2f42c8bff1bd1fa0ad8b68d3eec105638d` |

### Coût CPU de la partie mesurée

Quatre exécutions indépendantes de la sonde, soit 16 passages par version et par scène.
Les colonnes donnent la médiane des quatre médianes de série. Les instructions sont arrondies
à l’unité et les temps à la nanoseconde. Les pourcentages utilisent les mesures non arrondies.

| Scène | Instructions g28 → candidat | Écart | CPU en µs g28 → candidat | Écart | Écarts CPU des quatre séries |
|---|---:|---:|---:|---:|---|
| scaffolding_stat | 91910 → 80455 | −12,46 % | 8,837 → 8,455 | −4,33 % | +0,12 / −3,40 / −6,92 / −6,58 % |
| Mall_Ambush | 458914 → 378359 | −17,55 % | 46,995 → 43,885 | −6,62 % | −6,17 / −10,48 / −6,10 / −10,14 % |
| TO_arena | 60517 → 55449 | −8,37 % | 5,882 → 5,697 | −3,15 % | −3,32 / −0,89 / −2,97 / −2,03 % |
| Flight, Avenue | 543306 → 510022 | −6,13 % | 56,858 → 58,959 | **+3,70 %** | +6,30 / −0,16 / +1,96 / +3,69 % |

Le nombre d’instructions baisse dans les quatre scènes. Sur Avenue, le temps CPU augmente
dans trois séries sur quatre. Le Mac exécutait aussi d’autres compilations. Les cycles
varient fortement entre passages, par exemple de −28,45 % à +21,32 % d’écart sur Avenue.
La régression de temps observée interdit de conclure à un gain systématique. Le temps de la
trame complète et le coût de la rasterisation sur console restent à mesurer par le propriétaire.

## Parité du jeu, cinq couples de relectures

Même exécutable de contrôle `me_auto_player` construit de chaque côté en Release, mêmes données
et mêmes entrées par couple. `ME_GC=indexed`, `ME_ROUTE_TICKS=1`, `ME_ROUTE_COST=1`,
`ME_ROUTE_STATE_HASH=1000`, particules locales activées. Pour les chapitres, table de campagne,
`AMR_STREAM_UNITS=8192`, route `patient`, chargement console et graines du manifeste du jeu.
SP09 utilise aussi les menus. Le code est basé sur `d27d32d96`. Pour le parcours complet de
l’usine uniquement, les deux lecteurs reçoivent la route corrigée de `51c39bbe0` comme en g30 nº 7.
Aucun remplacement de cette route dans la branche.

Les trois fichiers `ticks.csv`, `cameras.tsv` et `state.tsv` sont identiques octet pour octet
pour chacun des couples. Le tableau donne les 16 premiers chiffres hexadécimaux de chaque SHA-256.
La trace d’état couvre `LastRenderTime` à chaque tick et les propriétés de tous les objets tous les
1 000 ticks. Comparaison séparée du monde final et, à chaque tick, du numéro, de la zone, du point
de contrôle, du hash de position et de physique, des pas de script, du nombre d’acteurs et des appels
de collision. Les mesures de temps et de mémoire sont exclues de l’égalité.

| Parcours | Ticks | Dernier point | Monde final | SHA ticks | SHA caméras | SHA états | Sortie des deux |
|---|---:|---|---|---|---|---|---:|
| Flight | 16382 | Plaza | `842909691c482501` | `5254237e3d4a7441` | `17850804f5347629` | `d1462212c1fba55e` | 0 |
| SP04 | 23131 | Train_Ride_End | `0a9528133f3176bb` | `a231b7d73adb2bef` | `0fd4bf5e39d572df` | `fc66b8343d40583d` | 1 |
| SP05 | 25621 | LastCP | `3b0768009500048a` | `e46d01e0b4bfd678` | `aab3c2ea1a378530` | `a35fafeb71bf4719` | 1 |
| SP06 | 19419 | Pursuit_chase_end | `6bdc4119556efb2d` | `0d0b02d467574e01` | `f252aa4daaac016a` | `2e100151766b2849` | 0 |
| SP09 | 24301 | End_game | `a198b5b39ea6754d` | `a55131a5e2d550d9` | `d6b0fb38060babbf` | `8110ae6a58d79551` | 0 |

Sur 108 854 ticks, aucune divergence dans les champs vérifiés. Trois lecteurs sur cinq
sortent avec succès. SP04 traverse aussi la zone 13. SP05 traverse la zone 9, manque la 7 et
comptabilise 23 833 ms de blocage. Les lignes `not drawn` sont les mêmes des deux côtés
(0, 37, 24, 1, 23), tout comme les `native gap` (10, 12, 11, 10, 13). Les manques du témoin
restent présents. Avec la route d’usine originale de g28, les deux lecteurs s’arrêtent ligne 399,
tick 15 119. Le premier essai SP09 sans le chargement console s’arrêtait à Server_room au tick
18 446 des deux côtés. Ces deux essais sont exclus des cinq couples ci-dessus.

| Instructions hôte moyennes par tick | g28 | Candidat | Écart |
|---|---:|---:|---:|
| Flight | 2195652 | 2193576 | −0,095 % |
| SP04 | 1806710 | 1810368 | +0,202 % |
| SP05 | 2470941 | 2468030 | −0,118 % |
| SP06 | 1838459 | 1837929 | −0,029 % |
| SP09 | 2075098 | 2078045 | +0,142 % |

La somme des instructions des ticks passe de 227 196 146 637 à 227 233 488 650 (+0,0164 %).
Une seule paire par parcours ne permet pas de garantir un surcoût nul. Ces mesures incluent
le jeu entier, y compris les destructions de propriétés que g28 omettait.

## Textures BC

Lecture des en-têtes VTX1 et de chaque descripteur de mip BC1, BC2 ou BC3 des répertoires
`textures` et `characters` des cinq parcours. Pour chaque dimension en texels et en blocs
de quatre texels arrondis au supérieur, la valeur est non nulle et n’a qu’un bit actif.
Les plages de données s’arrêtent toutes dans leur fichier.

| Parcours | VTX1 | Textures BC | Mips BC | Dimensions NPOT en texels ou en blocs |
|---|---:|---:|---:|---:|
| Flight | 5064 | 4942 | 28694 | 0 |
| SP04 | 1501 | 1398 | 8225 | 0 |
| SP05 | 1664 | 1532 | 9106 | 0 |
| SP06 | 902 | 849 | 4907 | 0 |
| SP09 | 591 | 544 | 3532 | 0 |
| Total | 9722 | 9265 | 54464 | 0 |

## Tests hôte

Le filtre public `amr_unit_tests me_` compte 1 199 cas, 479 réussites, 0 échec, 0 assertion
en échec, 1 cas partiel (`me_loose_prop_waits_for_its_switch`) et 719 cas ignorés. Le témoin
comptait 476 réussites, le même cas partiel et 719 cas ignorés. Ces derniers ne valent pas
une validation avec données privées.

Avec `--no-skip`, les 14 cas ciblés sur les tables, les sept permutations GXM, les deux
contrôles d’interface, la première soumission et Flight passent. Le contrôle
`scene_tables_of_the_flight_levels_show_what_the_zones_show` compare 1 856 paires d’images
de textures entre le pack et les zones E0–E8. Aucun élément absent, supplémentaire ou
avec une image différente.

Les filtres `me_timer_releases_string_locals`, `test_me_pain_synthetic`,
`me_scene_order_matches` et `vm_decoded_code` couvrent neuf cas. Tous passent sous LLVM LSan
en Release, puis sous ASan et UBSan ensemble (`-O0 -fsanitize=address,undefined
-fno-omit-frame-pointer`, arrêt à la première erreur). Le lecteur instrumenté a ensuite
joué la fenêtre de 40 secondes à partir de Start sur Flight. Les 1 200 états correspondent
octet pour octet à ceux du lecteur Release, SHA-256 `25f98ec7185a469fb994f022cf0db2535502b1247ea9da552352555f874bb3cb`,
monde final `76825be3a335fd86`. La vérification ASan et UBSan sur données privées couvre cette
fenêtre seulement. LSan et Apple leaks couvrent le parcours entier jusqu’à Plaza.

### Vérification des fichiers recuits

Les lecteurs privés du Mac acceptent la révision témoin `c3455b7933f79120…` par
`ME_TRIAL_REVISION`. La révision produite par le candidat est `b53079b6af08f19a…`.
Les outils des deux versions ont régénéré séparément SP00, Edge et les zones installées
de Flight. La comparaison de `tools/deploy/trial_cook.py` valide les mêmes 254 AMB1,
175 ALC et 10 index. Les ALC sont identiques en entier. Pour les AMB1, seuls la révision
et le CRC de l’en-tête sont contrôlés séparément. Les empreintes des index sont comparées
dans leur ordre après vérification de leur signature. Sur les fichiers ainsi régénérés,
`test_me_pain_edge` et `me_sp01_edge_start_matches_the_adopted_checkpoint_and_story_login`
passent sans cas ignoré sur le témoin et le candidat.

## Compilation VitaSDK et appels ARM

Compilation locale par `tools/deploy/recipes/build.sh vita` en Release, GCC 15.2.0,
ARMv7-A ELF32 EABI5 hard-float, `ME_AUTO_PLAYER=ON`, tas de 272 Mio, `ME_TRIAL=0`.
Les sources du build et du worktree sont identiques dans `src/`. Le contrôle de révision
hôte et ARM de la recette passe. Les deux tests de `tests/test_post_waits.py` sur les objets
ARM et `unzip -tq` sur le VPK passent aussi. Le nouveau contrôle des appels directs échoue
sur les relocalisations enregistrées du témoin. Aucun symbole WaveOut dans l’ELF.

| Section ou appel direct | g28 | Candidat | Écart |
|---|---:|---:|---:|
| `.text` en octets | 7 787 748 | 7 781 144 | −6 604 |
| `.rodata` en octets | 504 960 | 504 960 | 0 |
| `.data` en octets | 5 466 | 5 466 | 0 |
| `.bss` en octets | 503 888 | 503 888 | 0 |
| `operator new` y compris `nothrow` | 3 | 0 | −3 |
| `malloc`, `calloc`, `realloc`, `aligned_alloc`, `memalign` | 0 | 0 | 0 |
| `fopen` | 0 | 0 | 0 |

Comptage par `arm-vita-eabi-objdump -r` sur les sections de code de `render.cpp.obj`
dont le nom contient `Renderer10draw_frame`, relocalisations d’appel et de saut ARM ou Thumb.
Quatre branches de croissance `_M_realloc_append` des vecteurs de tri restent compilées.
La construction de messages d’erreur et les exceptions peuvent aussi allouer. L’inspection
des appels directs ne couvre pas les appels transitifs. Les zéros à l’exécution dans le
tableau des commandes concernent les listes et les soumissions mesurées sur Mac.

| Sortie locale | Octets | SHA-256 |
|---|---:|---|
| ELF | 13 459 184 | `36d8af3599189ca7789534dd0084c9041425d001b654c8b7a87c001f5f118d0a` |
| VPK | 6 778 168 | `de072c54db1f9efa8d8822cb8462fefc5e50aa083af877203ac3bafa417bc7fd` |
