# g30 nº 8 — Chargement et arrivées de niveaux

Base locale `51c39bbe0a587f859f271a59dc2e72e3ff39694f`, branche `feat/g30-load-stutters`. Mac ARM64, Release, Ninja `-j2`. Zéro passage Vita, aucune installation. La décision d’intégration revient à Opus 5.6 Medium.

## Résultats

Les trois chapitres mesurés avec leurs caches de corps valides demandent environ 2 Mio de moins chacun au lecteur de paquets. Le temps CPU médian du thread de jeu pendant le démarrage baisse de 2,2 à 5,5 %. Le temps écoulé baisse sur Flight et Mall et augmente de 11 ms sur Factory. Ces résultats ne donnent aucune estimation fiable des 43 à 47 secondes sur carte.

Les cinq parcours instrumentés reproduisent les entrées, la physique, les caméras, les empreintes d’état exportées et le monde final. Deux contrôles de couverture de zones échouent déjà sur la référence. Certains pics augmentent. La disparition des saccades sur console reste à démontrer.

## Changements retenus

- Le lecteur conserve le curseur du fichier entre les lectures directes et réutilise la fin de fenêtre lorsqu’une petite demande la chevauche. Un repositionnement ou une lecture incomplète qui échoue invalide le curseur. Les limites, les tailles demandées par les parseurs, les contrôles d’identité et les CRC restent en place.
- L’instanciation complète réserve un octet par case du linker pour détecter les cycles et retrouver les objets déjà construits. Chaque accès vérifie que la case contient le pointeur demandé. Les objets extérieurs et les reconstructions partielles restent indexés par adresse. La résolution des archétypes, les défauts de classe et le moment d’application de la configuration sont inchangés.
- La préparation privée conserve le résultat de la première recherche d’import dans le linker actif, avant tout remplacement par un export privé. Les absences et objets synthétiques restent distingués. Les contrôles à l’admission, les unités facturées, les changements de visibilité et les délais sont inchangés.
- Le thread de jeu cherche le libellé de la zone dans les banques chaînées. Seul le lecteur audio développe la liste ordonnée des sons avec la sortie threadée. L’absence de libellé conserve le plan précédent. La voie synchrone conserve son comportement.

Les travaux `03fae1e15` et `046e056a8` ont été examinés séparément. Leurs changements de recherche musicale, de vérification des imports, de terrain et de collision ne font pas partie de cette comparaison. L’objet `8aa5e16b1` était absent des deux bases Git locales. Aucun changement de shader, de rendu, d’upload, d’algorithme de collision, de format ou de valeur propre à une carte.

## MEASURED — Démarrage

Cinq paires par ligne, ordre alterné AB puis BA, nouveau processus à chaque fois, cache du système de fichiers non purgé. Les valeurs sont des médianes avant → après. La portée va de l’entrée de `Sp01VitaSession::boot` au retour réussi, avec une mesure supplémentaire jusqu’à la fin de `start`. Les autres compilations et replays en cours affectent les temps écoulés. Les temps CPU du thread principal excluent l’attente des autres threads. Le lecteur hôte ne mesure ni le transfert GXM initial ni le temps jusqu’à l’affichage physique.

| Données | CPU boot, ms | Temps écoulé boot, ms | Temps écoulé avec start, ms | Allocations C++ du thread de jeu |
|---|---:|---:|---:|---:|
| Flight, 24/24 AMB1 | 576,68 → 558,82 | 795,88 → 715,31 | 839,00 → 765,65 | 975 748 → 895 232 |
| Mall, 26/26 | 676,77 → 639,88 | 901,09 → 836,10 | 949,06 → 885,60 | 1 048 268 → 954 249 |
| Factory, 20/20 | 592,90 → 579,76 | 1 208,68 → 1 219,36 | 1 280,26 → 1 291,75 | 943 586 → 867 614 |
| Factory, UPK sans cache | 698,35 → 660,37 | 3 138,08 → 3 361,40 | 3 162,93 → 3 425,69 | 941 848 → 865 876 |

Pour Factory, la première cuisson disponible était incompatible (ALC3 version 3 au lieu de 7). Les deux variantes utilisent les collisions version 7 de la base. Le test supplémentaire avec cache utilise les 20 paquets de départ et les AMB1 régénérés par le cuiseur de la base. Sans identifiant de pack, le repli normal hache 268 311 369 octets de sources au démarrage. Sur cette série, le contrôle des collisions prend 2 535 → 2 720 ms sans cache et 51 → 66 ms avec cache. La disponibilité des données de cuisson est donc à vérifier sur la carte avant d’attribuer un temps au lecteur.

| Données | Lectures comptées, identiques | Octets lus | Octets servis, identiques | Repositionnements après ouverture | Temps de lecture, ms |
|---|---:|---:|---:|---:|---:|
| Flight | 1 543 | 44 227 512 → 42 179 253 | 40 714 400 | 1 276 → 356 | 15,20 → 12,34 |
| Mall | 1 700 | 51 534 076 → 49 270 951 | 47 493 871 | 1 416 → 387 | 13,81 → 9,91 |
| Factory | 1 601 | 50 397 867 → 48 347 370 | 46 573 825 | 1 337 → 377 | 23,11 → 12,85 |
| Factory sans cache | 4 916 | 113 481 743 → 111 110 037 | 83 687 618 | 4 565 → 3 003 | 28,63 → 25,13 |

Les compteurs du contexte propriétaire couvrent les lectures comptabilisées par le moteur, dont la lecture anticipée. La sonde de repositionnement est placée aux appels de `fseek` de `PackageFile` après ouverture. La baisse porte sur les repositionnements et les octets. Le nombre de lectures reste constant. Les appels au noyau, les octets réellement transférés depuis le stockage et les accès des autres threads ne sont pas déduits de ces chiffres.

### Décomposition du démarrage avec AMB1

Médianes murales en ms des phases de `sp01::boot` et `Session::prepare`. Les sous-phases se recouvrent, les médianes ne s’additionnent pas. L’ouverture inclut les tables et leur décompression. La liaison inclut les dépendances et la résolution des imports. L’instanciation inclut les valeurs par défaut et la configuration. La préparation inclut la collision et la rétention des animations.

| Parcours | Config | Ouverture | Liaison | Instanciation | Préparation | Dont rétention |
|---|---:|---:|---:|---:|---:|---:|
| Flight | 40 → 42 | 43 → 43 | 125 → 125 | 258 → 227 | 313 → 291 | 142 → 132 |
| Mall | 42 → 44 | 47 → 47 | 139 → 134 | 295 → 260 | 368 → 358 | 179 → 174 |
| Factory | 45 → 42 | 41 → 42 | 209 → 241 | 385 → 356 | 529 → 493 | 298 → 281 |

## MEASURED — Parcours

Une paire instrumentée sur chaque parcours. Le programme hôte est `me_auto_player`. Les sondes privées utilisent `CLOCK_THREAD_CPUTIME_ID`, `CLOCK_MONOTONIC_RAW` et l’allocateur C++ du lecteur sur le thread appelant. La mesure de tick encadre `game.tick_pad(pad)` sur les ticks joués. Les pauses de chargement hors temps du jeu et le calcul des empreintes sont en dehors. Le p99 prend le rang supérieur. Toutes les valeurs de temps du tableau sont en ms.

| Parcours | Ticks | Dernier point | Sortie avant et après | CPU p99 | CPU max | Écoulé p99 | Écoulé max | Premier tick CPU |
|---|---:|---|---:|---:|---:|---:|---:|---:|
| Flight | 16 351 | Plaza | 0 | 24,07 → 23,49 | 290,79 → 295,19 | 44,75 → 28,44 | 556,59 → 338,17 | 7,13 → 6,67 |
| Ch. 4 | 23 055 | Train_Ride_End | 1 | 22,94 → 22,86 | 58,10 → 54,97 | 54,61 → 38,02 | 187,25 → 114,72 | 7,62 → 7,40 |
| Ch. 5 | 25 629 | LastCP | 1 | 39,12 → 38,53 | 130,07 → 125,46 | 100,06 → 62,48 | 328,03 → 250,58 | 12,36 → 12,58 |
| Ch. 6 | 19 481 | Pursuit_chase_end | 0 | 103,87 → 101,67 | 221,16 → 201,29 | 215,74 → 173,90 | 876,92 → 718,34 | 8,11 → 8,41 |
| Ch. 9 | 24 121 | End_game | 0 | 4,61 → 4,54 | 12,02 → 12,68 | 29,37 → 16,53 | 128,38 → 48,58 | 6,09 → 5,66 |

Les durées murales sont particulièrement sensibles à la concurrence sur le Mac. Les maxima CPU de Flight et du chapitre 9 augmentent. Le premier tick de Mall et de Factory aussi. Aucun gain général de cadence n’est déduit de cette paire.

### Arrivées et audio

Les recherches sont celles du linker actif pendant la liaison privée des imports. Les allocations privées portent sur `advance_private`. Le temps de publication inclut la collision et les rappels. Le compteur de zone couvre les appels de `preload_zone` depuis la boucle, hors démarrage. Les colonnes de temps indiquent les maxima CPU par tick en ms.

| Parcours | Recherches | Allocations privées | Max privé | Max admission | Max publication | Allocations de zone |
|---|---:|---:|---:|---:|---:|---:|
| Flight, route originale | 0 → 0 | — | — | — | — | 117 → 0 |
| Ch. 4 | 38 389 → 19 433 | 2 880 564 → 2 813 768 | 3,71 → 3,78 | 0,115 → 0,121 | 9,68 → 10,25 | 116 → 0 |
| Ch. 5 | 25 484 → 13 144 | 1 965 155 → 1 920 267 | 2,12 → 2,02 | 0,139 → 0,086 | 8,14 → 6,93 | 112 → 0 |
| Ch. 6 | 19 933 → 10 452 | 1 816 128 → 1 783 184 | 1,73 → 1,72 | 0,216 → 0,138 | 27,96 → 32,63 | 75 → 0 |
| Ch. 9 | 30 819 → 15 452 | 2 230 398 → 2 175 963 | 8,99 → 9,83 | 0,143 → 0,175 | 11,02 → 10,00 | 78 → 0 |

Les 42 préchargements de zone observés en jeu passent de 498 allocations à zéro. Le premier préchargement de chaque démarrage passe de 13 à zéro. L’audio signale zéro lecture de forme d’onde sur le thread du jeu et zéro erreur. Les démarrages à froid varient respectivement de 189 à 190, 0 à 11, 11 à 10, 73 à 79 et 0 à 0. Les blocs PCM font l’objet de deux séries distinctes décrites plus bas.

| Point, ticks depuis zéro | Max CPU de tick | Max préparation anticipée | Max publication |
|---|---:|---:|---:|
| LoadingBay_LowerDoor, 4480–4881 | 23,31 → 19,82 | 1,21 → 1,07 | 22,61 → 19,52 |
| TO_arena, 10715–13048 | 40,89 → 39,63 | 4,98 → 4,62 | 24,99 → 24,56 |
| Pursuit_chase, 16704–18441 | 111,83 → 109,03 | 0,020 → 0,020 | 27,96 → 32,63 |
| Mall_Ambush, 18554–19532 | 41,87 → 39,08 | 0,029 → 0,018 | aucune |

Chaque maximum peut se produire à un tick différent. À Pursuit_chase, la publication la plus chère reste au tick 16 780. Le maximum de tick arrive vers 18 330. Sur Mall_Ambush, la chronologie hôte ne reproduit aucune publication dans cette fenêtre. Ces observations ne localisent pas les pics de 202, 177, 139 ou 111 ms de la console.

## Attribution des pics musicaux et de la première image

Dans 32 activations historiques de `SeqAct_CrossFadeMusicTracks_2` rapprochées par numéro de frame entre les journaux et les compteurs binaires, l’écart maximal entre le temps propre de l’action et `music` est de 0,505 ms. Exemple G17, frame 10 218, avec 39,111 ms pour l’action, 38,917 ms de recherche de banque et 0,585 ms pour le tick audio. Dans `Kismet::music_bank`, le chronomètre encadre la recherche par nom. Le premier accès peut achever la reconstruction de l’index. Le lot nº 1 traite déjà ce parcours. Le lecteur de la banque et le mixeur travaillent sur leurs threads. Ces mesures n’établissent aucun coût de 40 ms de décodage ou d’ouverture sur le thread du jeu.

La trace originale de Mall à 177 ms et celle de la première image à 247 ms manquent. Dans `scene_app.cpp`, l’intervalle court d’un prélèvement d’entrée au suivant. La publication initiale précède la boucle. La première soumission peut se terminer pendant le tick suivant. L’attente du dessin précédent, la capture, la préparation des indices et la soumission ne peuvent donc pas être imputées au seul premier tick. Les compteurs exclusifs plafonnent à 131,070 ms. Une valeur plafonnée ne permet pas de déduire le temps exact.

## Reproduction et limites

- Révision privée de lecture AMB1 et ALC de la base, mêmes fichiers avant et après. Les sondes de temps restent hors de l’ELF. Le lecteur ANP1 exige sa propre révision exacte. Les deux exécutables instrumentés retombent sur les UPK pour ces animations. Les scènes sont séparées, sans pack VLP. Les cinq parcours utilisent `ME_GC=indexed`, `ME_ROUTE_TICKS=1`, `ME_ROUTE_STATE_HASH=1000`, `ME_ROUTE_SOUNDS=1` et `AMR_TRACE_ARRIVALS=1`.
- Flight suit la route originale. Pour les autres, utiliser `patient()` sur les routes de cette base, les points de départ et graines des recettes de chapitre, et 8 192 unités. Modèle de console pour les chapitres 4, 5 et 6. Chapitre 9 avec menus et sans ce modèle jusqu’à la fin. Factory utilise les paquets bruts pour le parcours complet.
- Comparaison binaire des fichiers de ticks, de caméras et d’états sur 108 637 ticks. L’empreinte des dates de rendu est contrôlée à chaque tick, celle des propriétés tous les 1 000 ticks et le monde à la fin. Les 229 admissions listées suivent les mêmes ticks et le même ordre. Seule la colonne de mémoire diffère dans les tables de progression. Ces contrôles ne comparent pas toute la mémoire à chaque tick ni les pixels produits par GXM.
- Avant et après, le chapitre 4 visite aussi la zone 13. Le chapitre 5 visite la 9 et saute la 7. Le rapport du chapitre 5 indique également un échec au dernier point, avec zéro étape restante. Ces deux retours 1 sont conservés.
- Les compteurs de phase sont remis à zéro après chaque tick joué. Une tranche exécutée pendant une attente de niveaux est donc rattachée au tick joué qui suit. Les 203 indications de visibilité `shown` du streaming anticipé concordent aussi, dans l’ordre et au même tick. Flight n’émet aucune ligne de ce type sur sa route originale.

## Contrôles sur Mac

- Suite publique `amr_unit_tests` en Release, 2 758 cas, 1 530 réussites, 4 partiels, 1 224 ignorés, zéro échec. Les cas ignorés ne valident aucune parité.
- Avec données locales et `--no-skip`, le test de script de l’arène et les six cas `me_campaign_slice_` passent. La première soumission, le maintien de la file audio, les huit cas `audio_stream_` et les sept cas `gxm_swizzle_` passent également.
- Les nouveaux tests couvrent le chevauchement de fenêtre, les cycles d’archétypes dont les identifiants se recouvrent, les fournisseurs privés et actifs ainsi que la présence des listes de sons dans deux banques. Les tests existants du mixeur comparent des échantillons PCM et des événements sur des cas synthétiques.
- Sur les cinq jeux de fichiers VTX1 séparés, 9 452 fichiers de textures et 270 de personnages ont été examinés. Les 9 265 fichiers BC1 à BC3 contiennent 54 464 niveaux de mip. Zéro dimension NPOT, en pixels comme en blocs, et zéro plage hors fichier. Ce contrôle exclut le contenu des packs et la mémoire GPU.

### Deuxième paire, Release sans sondes de temps

Sur 108 637 ticks supplémentaires par version, les fichiers de ticks, de caméras et d’états sont encore identiques octet par octet par paire. Seule la colonne de mémoire de la progression change. Les 229 admissions et 203 changements de visibilité concordent. Les retours des cinq processus correspondent à la première série. Les empreintes du monde final sont les suivantes dans l’ordre Flight, 4, 5, 6, 9.

| Flight | Ch. 4 | Ch. 5 | Ch. 6 | Ch. 9 |
|---|---|---|---|---|
| `f9e9e55d73c9b258` | `2d1f19e2420288da` | `6ecc7d3eb16bb8b5` | `ff61cce15e1e12c5` | `ddbb5a4111a4d16a` |

La référence annonce respectivement 9, 14, 111, 0 et 0 chargements ANP1 au démarrage. La version modifiée en annonce zéro, sa révision moteur ayant changé. Le chemin de repli sur les paquets reproduit les traces. Cette paire valide ce repli, mais ne permet pas de comparer les temps à cache d’animations constant. Pour une installation complète, recuire les caches en suivant les règles d’identité du projet.

### Contrôle des personnages et des événements

Une paire Release supplémentaire par parcours avec `ME_ROUTE_DRAWS=1`, `ME_ROUTE_VOICES=1` et `ME_DEVICE_RECORD`. Les personnages des chapitres 4, 5 et 9 viennent de la même cuisson locale complémentaire pour les deux versions. Ce mode charge les personnages, capture les poses et interroge la visibilité. Les durées de parcours diffèrent de celles des séries sans capture. Les comparaisons se font à mode identique.

| Parcours | Ticks joués | Lignes de sommets hachées | Observations de personnages | Masqués | Manquants | Sortie |
|---|---:|---:|---:|---:|---:|---:|
| Flight | 16 382 | 75 317 | 692 | 12 | 0 | 0 |
| Ch. 4 | 23 235 | 60 555 | 855 | 0 | 0 | 1 |
| Ch. 5 | 25 621 | 114 152 | 1 619 | 0 | 0 | 1 |
| Ch. 6 | 19 419 | 80 075 | 1 202 | 12 | 0 | 0 |
| Ch. 9 | 29 011 | 104 934 | 3 827 | 140 | 1 | 1 |

Sur ces 113 668 ticks, les fichiers de dessin, d’empreintes des sommets animés, de niveaux de détail, de ticks, de caméras et d’états sont identiques octet par octet par paire. Les 21 792 lignes d’événements et de présentation hôte concordent. Les 435 033 empreintes décrivent les sommets calculés sur Mac. Le contrôle ne lit aucun pixel GXM.

Le seul personnage signalé manquant, `TdBotPawn_Assault_219`, est au tick 5 197 en zone 2 du chapitre 9 avec les deux binaires. Le personnage a la case 5, l’indice de maillage −1 et un numéro de pose nul. Le parcours atteint `End_game` dans les deux cas. Ce défaut préexistant empêche de certifier que tous les personnages sont présents.

Les décisions du gestionnaire de voix concordent. Sur les 287 premiers blocs audibles consignés, l’ordre des sons et des locuteurs concorde. 38 lignes diffèrent par le tick du relevé ou l’énergie arrondie, dont 8 par l’énergie. En répétant le binaire de référence seul, Mall montre 5 lignes différentes sur 65 et Factory 13 sur 56, dont 5 énergies différentes sur Factory. La lecture de la file des blocs audibles se fait au tick du jeu. Ces relevés ne suffisent pas à déterminer si les échantillons sont identiques.

## Binaire Vita

Deux builds Release via `tools/deploy/recipes/build.sh vita`, avec VitaSDK GCC 15.2.0, ARMv7-A, `ME_AUTO_PLAYER=ON`, tas de 272 Mio et révision de production calculée à partir des sources, sans substitution de révision. La section `.text` mesurée par `arm-vita-eabi-size -A` passe de 7 787 748 à 7 787 746 octets (−2). Aucun symbole WaveOut dans les deux tables de symboles. Les deux archives VPK passent `unzip -t`. Aucune connexion à la console.

Les listes d’appels et de sauts externes extraites du désassemblage ARM concordent pour `Renderer::draw_frame`, `Renderer::prepare_lod` et `AudioMixer::Output::render`. Aucun nouvel appel direct à l’allocateur, à `fopen` ou à `fclose`. La première fonction conserve ses trois appels à `operator new` et quatre chemins de croissance de vecteurs. Cette vérification statique ne compte pas les appels indirects ou les allocations réellement exécutées.

| Fichier | SHA-256 |
|---|---|
| ELF | `4946d1c7b344b1623e3e696c7778d7aac93f8b3a9007db47078238fdb42e5be6` |
| VPK | `14585a1381086e15e974cb99524766f3c633198ec8cbd115e2f8745235e5ec1f` |

## Contrôles mémoire

Les quatre tests ajoutés et `me_campaign_arena_refreshes_the_prepared_script_before_its_turn` ont tous été exécutés avec `--no-skip`, une fois sous ASan et UBSan puis séparément sous LeakSanitizer. Aucun diagnostic. Le binaire ASan et UBSan compile le moteur, le rendu des personnages et six unités de test avec `-O0 -fsanitize=address,undefined -fno-omit-frame-pointer`. LeakSanitizer est chargé séparément sur le binaire Release complet du Mac.

Les filtres supplémentaires `instance_`, `package_`, `streaming_` et `audio_stream_` donnent 77 réussites et 3 cas ignorés sous ASan et UBSan, puis 120 réussites et 15 cas ignorés sous LeakSanitizer. Ces nombres incluent les cas ciblés qui satisfont le filtre. Les parcours complets utilisent des exécutables Release sans instrumentation de détection d’erreurs mémoire.

## Vérification du mixage

Le banc d’essai privé calcule une empreinte SHA-256 du bloc stéréo int16 après conversion dans `AudioMixer::tick_frames`. Il conserve le numéro, la taille et l’empreinte de chaque bloc. Aucun échantillon n’est enregistré. Cette instrumentation est absente des binaires livrés.

Le port simulé de `me_host_audio.h` crédite aussitôt les échantillons joués et annonce une file vide. Après le premier envoi, `MeAudioBridge::install_live_sink` peut donc demander à `audio_reserve_frames` un bloc supplémentaire pendant une attente ou une extension du bloc courant. La quantité dépend des réveils du thread et des commandes déjà en attente. Sur les cinq paires sans correction du banc, les blocs produits divergent, dès le bloc 17 à Mall (numérotation depuis zéro). À Mall, la référence produit 34 477 blocs dont 8 848 de 1 024 échantillons stéréo et la version modifiée 34 437 dont 8 808 de 1 024. La comparaison des états reste exacte.

La seconde expérience fixe uniquement la valeur `frames_queued` du port simulé à 8 192, le seuil de préremplissage. Elle conserve le mixeur et le lecteur sur leurs threads, l’attente hôte des données et les commandes du jeu. Elle compare la sortie du mixeur avant adaptation au port, à demande égale. La gestion des retards sur matériel reste à tester.

| Parcours | Blocs PCM comparés à demande fixe | Échantillons stéréo par version | Blocs différents |
|---|---:|---:|---:|
| Flight | 16 351 | 26 161 601 | 0 |
| Ch. 4 | 23 055 | 36 888 001 | 0 |
| Ch. 5 | 25 629 | 41 006 402 | 0 |
| Ch. 6 | 19 481 | 31 169 601 | 0 |
| Ch. 9 | 24 121 | 38 593 602 | 0 |

À demande fixe, les tailles et empreintes des 108 637 blocs concordent, soit 173 819 207 échantillons stéréo par version. Les ticks, caméras, états, empreintes finales et codes de sortie des deux séries audio concordent par paire.

## Intégration et mesures à faire sur console

La comparaison locale des fichiers modifiés par trois voies, sans modifier les autres branches, ne produit aucun conflit de code ou de test avec `750b4ae84`, `046e056a8` et `c7c52c339`. Elle exclut l’index généré du registre, qui doit être régénéré après intégration. Les branches locales `041a47165` et `8e0d21e41` n’avaient pas de fichier source ou de test commun avec cette série. Ces contrôles ne valident pas l’exécution des lots combinés.

Le propriétaire de la console devra comparer les deux versions sur la même carte avec des données recuites pour chacune. Prévoir au moins cinq paires alternées par route, en séparant les démarrages à froid et à chaud. Conserver les journaux de démarrage et les compteurs binaires de chaque passage.

1. Mesurer le délai du choix de chapitre à la première image présentée. Ventiler ouverture de paquets, décompression, liaison, instanciation, collisions, animations, scènes, maillages, textures et shaders. Relever les réussites des caches et distinguer les appels stdio des lectures physiques.
2. Conserver les deux premières images et les fenêtres autour de LoadingBay, TO_arena, Mall_Ambush et Pursuit_chase. Comparer p99 et maximum des images, les temps de streaming, admission, publication, transfert GPU, capture, soumission et attente. Utiliser des durées non saturées pour les phases supérieures à 131 ms.
3. Vérifier la file audio, les blocs ajoutés, les retards, les coupures, les transitions musicales et les sorties de combat. Contrôler les ressources effectivement présentées et les allocations dynamiques dans le rendu. Conserver les anomalies de référence lors de la comparaison.

Aucune conclusion sur la disparition des pics ou le temps absolu de chargement sur Vita.

## Traçabilité

Les changements locaux couvrent le lecteur (`0f210a05c`), l’instanciation (`ff0f96a5e`), les imports (`db1c12c3d`) et les banques audio (`ad58505db`). Les quatre changements sont inscrits dans la [fiche moteur](../../docs/engine/perf-chapter-load-work.md). La commande `tools/engine_register.py --check 51c39bbe` renvoie 0 pour 671 entrées. Le volume système disposait de 31 Gio au départ et de 29 Gio après nettoyage.
