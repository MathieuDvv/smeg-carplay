[English](../README.md) · [Préversion 0.1.2](https://github.com/MathieuDvv/smeg-carplay/releases/tag/v0.1.2) · [Discuter en français ou en anglais](https://github.com/MathieuDvv/smeg-carplay/discussions)

# SMEG CarPlay sur Peugeot 2008

> [!CAUTION]
> **Projet expérimental, testé sur une seule Peugeot 2008 équipée du SMEG+ avec le logiciel SMEG5.4.B.R8.** Une grande partie du code a été écrite avec l’aide d’une IA. Le poste peut se bloquer, produire un bruit très fort ou devenir inutilisable. Aucune garantie. Vous assumez les risques de dommages, de pertes ou d’accident. **Si la version diffère, même d’un caractère, ou si vous avez un doute, ne branchez pas la clé.**

CarPlay filaire s’affiche sur l’écran tactile d’origine, sans boîtier supplémentaire ni modification du câblage. Après le premier appairage, on attend que la radio fonctionne, on insère la clé USB puis, à l’apparition de l’écran d’accueil, on la remplace par l’iPhone sur le même port.

Le module tient dans environ 1 Mo et s’exécute en mémoire vive. Il ne modifie pas le micrologiciel. Le lanceur d’origine garde une trace du démarrage dans son journal interne. La touche **MENU** permet de redémarrer le poste. Pour retrouver le système d’origine, redémarrez sans la clé.

## Ce que l’essai a montré

L’essai de la version 0.1.2 a duré **six minutes**. La voiture n’a parcouru que quelques mètres.

| Fonction | Résultat et limites |
| --- | --- |
| Écran et commandes | L’image de 400 × 240 pixels est agrandie à 800 × 480. La cadence atteint 19 images/s et baisse quand l’image change beaucoup. Le tactile fonctionne. |
| Musique et aide au stationnement | La musique a continué sans coupure pendant trois affichages des radars de recul. La voiture d’essai n’a pas de caméra. |
| Volume | La molette a été testée de 12 à 22 sur 30. Les niveaux supérieurs et la correction en fonction de la vitesse restent à vérifier. |
| Siri et appels | Siri répond via la touche SRC ou l’écran. Pendant un appel de trois minutes et demie, le correspondant a encore perçu un léger écho. |

Les longs trajets, la reconnexion automatique et la procédure complète avec `setup_key.py` restent à vérifier en voiture. CarPlay sans fil, les autres véhicules et les autres versions du logiciel ne sont pas pris en charge.

## Avant tout essai

Lisez les [consignes de sécurité et le guide d’appairage](installation-fr.md). Faites les essais **à l’arrêt, volume baissé**. Démarrez toujours sans la clé. Si elle est déjà branchée au démarrage, le son et l’affichage des radars peuvent manquer et le poste peut redémarrer seul.

## Participer

Sur le [forum du projet](https://github.com/MathieuDvv/smeg-carplay/discussions), indiquez le modèle, l’année et la version exacte du SMEG+. Vous pouvez aider en communiquant ces seules informations, sans installer le module. Si vous avez déjà fait un essai, précisez aussi le modèle d’iPhone, la version d’iOS, les étapes et le résultat. **Ne publiez jamais le dossier `CPAIR`, le contenu de la clé, un micrologiciel ou un journal brut.**

Pour aller plus loin, consultez les pages en anglais sur [l’architecture](architecture.md), [les essais](testing.md), [le dépannage](troubleshooting.md) et [les contributions](../CONTRIBUTING.md).

Projet indépendant sous [licence GPL-3.0-or-later](../LICENSE), sans affiliation ni approbation d’Apple, Peugeot, Citroën ou Stellantis. Merci notamment à [AllPlay](https://github.com/UnmetDecade/AllPlay). Voir les [bibliothèques et licences](../THIRD-PARTY.md).
