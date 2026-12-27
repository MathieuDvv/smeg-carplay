**[Français](#français) · [English](#english)** · [Discussions FR / EN](https://github.com/MathieuDvv/smeg-carplay/discussions)

## Français

> [!CAUTION]
> **Préversion expérimentale, écrite en grande partie avec une IA et testée sur une seule Peugeot 2008. SMEG5.4.B.R8 uniquement.** Le poste peut se bloquer, produire un son très fort ou devenir inutilisable. Aucune garantie. Vous assumez les risques de dommages, de pertes ou d’accident. Faites les essais à l’arrêt, volume baissé. Démarrez sans la clé USB et attendez la radio avant de l’insérer.

SMEG CarPlay 0.1.2 affiche CarPlay filaire sur l’écran tactile d’origine du SMEG+. Le module se lance depuis une clé USB et s’exécute en mémoire vive. Après l’appairage, l’iPhone prend la place de la clé sur le même port.

Lisez d’abord le [guide de sécurité et d’appairage en français](https://github.com/MathieuDvv/smeg-carplay/blob/main/docs/installation-fr.md). Téléchargez **les deux archives**.

| Fichier | Contenu |
| --- | --- |
| `smeg-carplay-0.1.2-key.zip` | Le dossier `FLYING` prêt à copier sur la clé |
| `smeg-carplay-0.1.2-source.zip` | Le code, la documentation et l’outil pour créer votre dossier privé `CPAIR`. Ne partagez jamais ce dossier. |

Depuis la version 0.1.0, la molette reprend les niveaux de la radio et sa correction en fonction de la vitesse. Le module garde davantage de son en réserve, donne la priorité à l’audio lors de l’affichage des radars, réduit l’écho et tente de se reconnecter si l’iPhone ne répond pas au démarrage.

**Essai de six minutes sur quelques mètres.** La musique a continué sans coupure pendant trois affichages des radars. Siri a répondu et la molette a fonctionné de 12 à 22 sur 30. Lors d’un appel de trois minutes et demie sans coupure, le correspondant a encore perçu un léger écho.

**À vérifier en voiture** — niveaux de volume supérieurs, correction en roulant, reconnexion automatique, longs trajets et procédure avec `setup_key.py`. [Présentation en français](https://github.com/MathieuDvv/smeg-carplay/blob/main/docs/fr.md).

## English

> [!CAUTION]
> **This is a vibecoded solution (written largely with an AI assistant), tested on ONE car only. I am not responsible for any bricked head unit, or for any other damage, loss or accident. No warranty. You use it entirely at your own risk.**

# SMEG CarPlay 0.1.2

Wired CarPlay on the original screen of a Peugeot 2008 with SMEG+ and firmware **SMEG5.4.B.R8**, started from a USB key and running in RAM.

| File | For |
| --- | --- |
| `smeg-carplay-0.1.2-key.zip` | The ready-made `FLYING` folder for the key |
| `smeg-carplay-0.1.2-source.zip` | The source, the documentation, and the tool that makes your own `CPAIR` folder. You need this one too |

Read [Safety](https://github.com/MathieuDvv/smeg-carplay/blob/main/docs/safety.md) and [Installing and pairing](https://github.com/MathieuDvv/smeg-carplay/blob/main/docs/install.md) before starting. Use **SMEG5.4.B.R8 only**. Start without the key and wait for the radio. Never share `CPAIR`.

## New since 0.1.0

- The volume dial reaches the radio's own maximum and works together with its speed correction.
- A larger sound reserve, and sound goes ahead of the parking display being drawn.
- Stronger echo suppression in calls.
- If the phone does not answer when CarPlay starts, a new connection is made automatically.

**Tested:** In one 6-minute session in one car: music through three parking displays without a gap or a lost packet, volume steps 12 to 22 without fighting the radio, Siri, and a call of 3.5 minutes without lost sound. The other person still heard a slight echo, less than before. The car only moved a few metres.

**Not confirmed in a car yet:** the top volume steps, the speed correction while driving, the automatic reconnect (it was not needed), long drives, and `setup_key.py`. The dial now gets much louder than before. Treat the first run like a test: parked, starting with the volume down. The full list is in `CHANGELOG.md`.
