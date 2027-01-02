ME-Setup v0.0.5 • Apple Silicon (arm64) • macOS 13.0+
English • Français ci-dessous

ENGLISH

Extract the entire archive. Keep ME-Setup, _internal and cook-tools together.
Python, FFmpeg and Homebrew do not need to be installed. Supply your complete
PC game installation. The game and VPK are distributed separately.

Double-click ME-Setup.command and choose en. Select the folder containing
TdGame and Engine. Enter base under Chapters for the tutorial and first
chapter. Prepare the data in a new folder on your Mac. Allow up to 10 GB
of temporary space for base.

This build is ad hoc signed and has no Apple notarization. If Gatekeeper
blocks it, check where the ZIP came from and verify its SHA-256. Only if
you trust the copy, open Terminal in the parent of the extracted ME-Setup
folder and run this command.

xattr -dr com.apple.quarantine "ME-Setup"

You can also run these commands from inside the extracted folder.

./ME-Setup.command --cli --help
./ME-Setup --cli cook --chapters base --game "/path/to/game" --output "$HOME/ux0_data_ready"
./ME-Setup --cli verify --output "$HOME/ux0_data_ready"
./ME-Setup --cli shrink --dry-run --output "$HOME/ux0_data_ready"

Update only the tutorial (~95 MB) on a v0.0.3 or v0.0.4 installation

Close the game and back up your data. Choose the tutorial update in the
app or use --tutorial-only. Allow 2 GB of working space on your Mac and
at least 220 MB free at the destination. Choose one existing installation,
such as the copy on your Mac.

./ME-Setup --cli cook --tutorial-only --game "/path/to/game" --output "$HOME/ux0_data_ready"

To update the card directly, replace --output and its path with
--usb "/Volumes/PS Vita" or --ftp 192.168.1.25:1337. Use the address shown
by VitaShell on a trusted private network. FTP is unencrypted. Version
0.0.5 fixes directory listings, deletion and renaming on VitaShell FTP.
Wait for verification to finish before stopping the server. After an
interruption, run the update again with the same destination and mode.
Sending an older copy later may overwrite this update. Install the matching
VPK separately.

Transfer prepared data over USB

Back up your data. Enable USB mode in VitaShell. Select the mounted volume
under /Volumes containing app or data. Specify the volume explicitly if
more than one drive matches.

./ME-Setup --cli transfer --output "$HOME/ux0_data_ready" --usb "/Volumes/PS Vita"
./ME-Setup --cli verify --output "/Volumes/PS Vita"
./ME-Setup --cli shrink --dry-run --output "/Volumes/PS Vita"

Replace PS Vita with the actual volume name. For automatic detection, use
--usb without a path. Eject the volume before unplugging the cable.


FRANÇAIS

ME-Setup v0.0.5 • Apple Silicon (arm64) • macOS 13.0 ou ultérieur

Décompressez l’archive entière. Gardez ME-Setup, _internal et cook-tools
ensemble. Aucun Python, FFmpeg ou Homebrew à installer. Le jeu et le VPK
ne sont pas fournis. Utilisez votre installation PC complète du jeu.

Double-cliquez sur ME-Setup.command puis choisissez fr. Sélectionnez le
dossier contenant TdGame et Engine. Pour le tutoriel et le premier chapitre,
saisissez base dans Chapitres. Préparez les données dans un nouveau dossier
sur le Mac. La préparation peut temporairement utiliser 10 Go pour base.

La signature est locale (ad hoc), sans notarisation Apple. Si Gatekeeper
bloque le démarrage, vérifiez la provenance et le SHA-256 du ZIP. Uniquement
si vous faites confiance à cette copie, ouvrez Terminal dans le dossier
parent du dossier extrait et exécutez la commande suivante.

xattr -dr com.apple.quarantine "ME-Setup"

Dans Terminal, depuis le dossier extrait, vous pouvez aussi utiliser

./ME-Setup.command --cli --help
./ME-Setup --cli cook --chapters base --game "/chemin/jeu" --output "$HOME/ux0_data_ready"
./ME-Setup --cli verify --output "$HOME/ux0_data_ready"
./ME-Setup --cli shrink --dry-run --output "$HOME/ux0_data_ready"

Mise à jour du tutoriel seul (~95 Mo) sur une installation v0.0.3 ou v0.0.4

Fermez le jeu et sauvegardez vos données. Choisissez la mise à jour du
tutoriel dans l’application ou utilisez --tutorial-only. Prévoyez 2 Go de
travail sur le Mac et au moins 220 Mo libres à destination. Sélectionnez
une seule destination existante, par exemple votre copie sur le Mac.

./ME-Setup --cli cook --tutorial-only --game "/chemin/jeu" --output "$HOME/ux0_data_ready"

Pour mettre la carte à jour directement, remplacez --output et son chemin
par --usb "/Volumes/PS Vita" ou --ftp 192.168.1.25:1337. Utilisez l’adresse
affichée par VitaShell sur un réseau privé de confiance. Le FTP n’est pas
chiffré. La v0.0.5 corrige le listage des dossiers, la suppression et le
renommage avec le serveur FTP de VitaShell. Attendez la fin des contrôles
avant d’arrêter le serveur. Après une coupure, relancez avec la même
destination et le même mode pour reprendre. Une ancienne copie envoyée
ensuite pourrait écraser cette mise à jour. Installez le VPK correspondant
séparément.

Transfert USB de la copie préparée

Dans VitaShell, activez le mode USB. Sélectionnez la racine du volume monté
dans /Volumes, contenant app ou data. Sauvegardez vos données avant envoi.
Avec plusieurs volumes possibles, indiquez explicitement la racine.

./ME-Setup --cli transfer --output "$HOME/ux0_data_ready" --usb "/Volumes/PS Vita"
./ME-Setup --cli verify --output "/Volumes/PS Vita"
./ME-Setup --cli shrink --dry-run --output "/Volumes/PS Vita"

Remplacez PS Vita par le nom réel du volume. Pour une détection automatique,
utilisez --usb sans chemin. Éjectez le volume avant de débrancher le câble.
