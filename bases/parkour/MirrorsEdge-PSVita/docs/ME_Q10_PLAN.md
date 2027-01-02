# Mirror’s Edge sur PS Vita — plan de reprise après Q10

**Décision du 20 décembre 2026.** Les essais sont en pause. On garde Q10 comme référence jouable pour le tutoriel (SP00) et le prologue (SP01). La priorité de reprise est de vérifier les règles de mouvement partagées avant de passer au chapitre suivant. La fidélité complète au jeu PC et les 30 images/s en continu restent à démontrer.

## Ce que l’on fige

- Code installé issu du commit `45108fc` sur `me/pt4-native-gameplay`. Garder ensemble l’exécutable et les données de Q10. Le VPK seul ne contient pas les données du jeu.
- La VM exécute le bytecode UnrealScript. Kismet enchaîne les événements du niveau. Le code natif du port réalise notamment les déplacements, les contacts, l’animation et les appels moteur. Certaines fonctions de physique sont appelées directement par le moteur, sans passer par la VM.
- Une règle commune a une seule implémentation. Un changement de niveau peut modifier la géométrie, les volumes, la gravité locale ou les paramètres d’un acteur. Toute différence volontaire doit venir des données ou d’un comportement PC documenté.
- Exemple vérifié sur le saut groupé. Le script initialise `HeightBoostLeft` à 60. La fonction native consomme ce supplément par pas entiers et balaie le déplacement pour respecter les plafonds. Le déplacement supplémentaire sans obstacle atteint 64 unités à 30 Hz et 60 à 60 Hz. Conserver cette différence observée dans la règle PC. Les huit approches de test franchissent les deux obstacles sur l’hôte. Une approche a aussi été vérifiée sur console.

## État mesuré à la pause

| Parcours | Résultat et limite |
| --- | --- |
| Tuto sur Vita, Q09 | 8 708 images, 29,73 images/s en moyenne. Les désarmements de Céleste passent de dos, de face et au ralenti. Pas de nouvelle passe complète du tuto sur Q10. |
| Prologue sur Vita, Q10 | Parcours ciblé jusqu’aux policiers, 6 419 commandes. Arme en main après désarmement, victime restée au sol. La chute utilise une approximation physique. Les autres angles restent à contrôler. |
| Transition du prologue, Q10 | 25,9 Mo de textures partagées gardés en mémoire vidéo et 15,5 Mo lus en avance. Préparation de la deuxième zone en 13,05 s, dont 1,16 s pour les textures. Le gel précédent d’environ 8 s est distinct. |
| Cadence sur Vita, Q10 | 960 × 544. Moyennes de 27,49 et 26,62 images/s sur les deux portions mesurées. Le premier chiffre inclut le gel. Le journal signale aussi des manques audio. |
| Dernière relecture complète du prologue sur hôte | À 30 Hz, fin atteinte après 9 241 commandes, zéro erreur et zéro fonction manquante signalée. À 60 Hz, arrêt après le repère 12 273 sur `Engine.Actor.FinishAnim`. Une passe précédente réussissait. Cause de la divergence à établir. Ces fréquences de simulation ne mesurent pas la cadence de la Vita. |

## Ordre de reprise

1. **Rendre la référence reproductible.** Reprendre les deux enregistrements depuis le début du prologue. Comparer les versions du code, les données, le point de départ et les états des personnages autour de `FinishAnim`. Identifier l’appelant et vérifier sur PC le moment où le script doit reprendre. Ne pas neutraliser l’attente pour forcer le succès. Sortie attendue — un test isolé et les deux parcours reproductibles sans erreur de VM.
2. **Inventorier les mouvements pour le jeu entier.** Extraire la table des mouvements, les classes héritées, paramètres, scripts et appels natifs déclarés. Relever séparément les mises à jour natives implicites, dans leur ordre d’exécution. Pour chaque mouvement, indiquer ce que le port lit, ce qu’il implémente, la preuve PC disponible et le test qui le couvre. Une entrée sans mesure reste à vérifier.
3. **Protéger la physique commune.** Priorité aux sauts, au groupé, aux murs et demi-tours, aux rebords, aux barres et aux réceptions. Rejouer les mêmes entrées à pas fixé en comparant avec le PC le début du mouvement, l’apogée, les contacts, la vitesse de sortie et la caméra. Couvrir les échecs légitimes et les plafonds. Toute correction globale doit conserver les cas déjà validés. En cas d’écart isolé, vérifier le niveau et ses paramètres avant de changer une constante commune.
4. **Réduire les interruptions.** Mesurer séparément le retrait des sept sous-niveaux et la préparation de la zone suivante. Vérifier l’ordre des événements Kismet, la visibilité, les références et la libération mémoire avant de regrouper le travail. Étudier ensuite la lecture anticipée de la géométrie. Conserver les collisions et les retours possibles, même quand les détails visuels lointains sont allégés.
5. **Valider les deux niveaux sur console.** Vérifier les combats et les armes des deux policiers, les animations, le son, les checkpoints et les reprises après chute. Mesurer les images lentes, les blocages et le son pendant deux parcours complets en 960 × 544. Viser d’abord 30 images/s stables, soit environ 33,4 ms par image sur la Vita. Évaluer le mode 60 seulement une fois cette base tenue.
6. **Ouvrir ensuite le chapitre suivant.** Relever les dépendances nouvelles du chapitre. Réutiliser les comportements validés. Garder la lecture des données, le rendu et les services UE3 séparés des mouvements et de l’IA spécifiques à Mirror’s Edge.

## Repères pour reprendre

Les données privées restent hors du dépôt. Dans le répertoire local `MirrorsEdge-Data/pt4-astra`, conserver le manifeste `bundles/q10/ready`, le journal `devices/q10/watch30.log`, les relectures `logs/q10base/` et les entrées `qa2tapes/`. Le montage du joueur provient de Q08. Les extraits de contrôle Q09 et Q10 sont distincts.

Voir [le chargement des textures](ME_TEXTURE_PACK.md), [le déplacement groupé](../src/core/movement.cpp), [les tests de parcours](../tests/unit/test_me_parkour.cpp) et [les tests des policiers](../tests/unit/test_me_sp01_kismet_ai.cpp).
