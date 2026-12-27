[Présentation](fr.md) · [English](install.md)

# Sécurité et appairage de l’iPhone

> [!CAUTION]
> **SMEG5.4.B.R8 uniquement.** Le module utilise des adresses mémoire propres à cette version. Le poste pourrait accepter une clé incompatible et subir des dommages. En cas de doute, arrêtez-vous ici. Ce projet expérimental est fourni sans garantie et à vos risques et périls.

## Sécurité

- Restez stationné pour l’installation, l’appairage et le dépannage. Ne manipulez pas le système en conduisant. Respectez les règles locales relatives aux écrans en voiture.
- Baissez le volume avant chaque démarrage. Le module agit sur le processeur audio et un bruit très fort peut survenir.
- Démarrez **sans la clé USB**. Attendez la radio avant de l’insérer. Sinon, vous risquez de perdre le son et l’affichage des radars de recul.
- L’affichage des radars peut ne pas prendre le relais. Vérifiez son fonctionnement à l’arrêt, dans un environnement dégagé. Contrôlez toujours les alentours du véhicule.
- Le poste peut se figer ou redémarrer à tout moment. Prévoyez une autre solution de navigation. Si l’écran reste noir ou bloqué, débranchez les périphériques USB, coupez complètement le contact, attendez quelques minutes puis redémarrez sans la clé.
- Le lanceur d’origine enregistre le démarrage. Tenez-en compte pour la garantie du véhicule.

## Préparer la clé sur ordinateur

Prévoyez une petite clé USB en FAT32, un câble USB de données, Python 3 et OpenSSL 3.4 ou plus récent. L’appairage initial nécessite deux passages dans la voiture, avec un retour à l’ordinateur entre les deux. L’outil de préparation a été testé sur ordinateur. Son utilisation de bout en bout reste à confirmer en voiture.

1. Sur la [page de la préversion](https://github.com/MathieuDvv/smeg-carplay/releases/tag/v0.1.2), téléchargez et décompressez séparément `smeg-carplay-0.1.2-key.zip` et `smeg-carplay-0.1.2-source.zip`.
2. Copiez le dossier `FLYING` de la première archive à la racine de la clé.
3. Dans le dossier extrait de la deuxième archive, celui qui contient `tools`, ouvrez un terminal et exécutez `python tools/setup_key.py new` une seule fois.
4. Copiez le dossier `my-key/CPAIR` à la racine de la clé, à côté de `FLYING`. Éjectez la clé proprement.

**Gardez cette clé et le dossier `my-key` privés.** Le dossier `CPAIR` contient des clés privées auxquelles l’iPhone fera confiance. Ne partagez jamais de copie de la clé USB.

## Premier passage dans la voiture

1. À l’arrêt, démarrez sans la clé, attendez la radio et baissez le volume.
2. Insérez la clé. L’écran d’accueil devrait apparaître au bout d’environ 15 secondes.
3. Retirez la clé et branchez l’iPhone déverrouillé au même port pendant environ 30 secondes. À cette étape, CarPlay ne s’affiche pas encore.
4. Débranchez le téléphone, remettez la clé et attendez dix secondes pour l’écriture de `DEVKEY.XML`.
5. Appuyez sur **MENU** et retirez la clé pendant le redémarrage du poste.

De retour sur l’ordinateur, ouvrez le même dossier source. Remplacez `E:/` par le chemin de votre clé dans la commande suivante.

```sh
python tools/setup_key.py pair E:/DEVKEY.XML
```

Copiez les quatre nouveaux fichiers `.PEM` de `my-key/CPAIR` dans le dossier `CPAIR` de la clé. Éjectez la clé.

## Deuxième passage dans la voiture

1. Reprenez les étapes 1 et 2, puis remplacez la clé par l’iPhone déverrouillé.
2. Sur l’iPhone, choisissez **Se fier**, saisissez le code sur le téléphone et autorisez CarPlay. L’interface devrait apparaître.
3. À la fin de l’essai, débranchez l’iPhone et remettez la clé pendant dix secondes pour enregistrer l’appairage et le journal. Retirez la clé avant le prochain démarrage.

Par la suite, attendez la radio, insérez la clé puis remplacez-la par l’iPhone lorsque l’écran d’accueil apparaît. Si le port reste vide environ deux minutes, le poste revient au système d’origine. La touche **MENU** permet également de quitter CarPlay.

En cas de problème, consultez le [guide de dépannage en anglais](troubleshooting.md). Le journal `CARPLAY.LOG` contient des informations sur le téléphone et des adresses réseau. Relisez-le et masquez les identifiants avant de communiquer un extrait.
