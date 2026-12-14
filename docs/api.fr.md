# API

En-tête : `include/imgui_app.h`, espace de noms `imgui_app`.

## `struct Font`
| Champ | Rôle |
|---|---|
| `name` | Clé pour `Window::font()`. |
| `file` | Chemin TTF/OTF. Un fichier absent est journalisé et ignoré. |
| `size` | Pixels. |
| `merge_file` | Second fichier optionnel fusionné derrière le premier (glyphes absents de `file`). |
| `merge_scale` | Taille de la police fusionnée relative à `size` (0,95 par défaut). |

## `struct Theme`
Couleurs (`ImVec4`, RGBA) et mesures de l'interface. Par défaut : fond sombre, un accent bleu, coins arrondis.
| Champ | Rôle |
|---|---|
| `window_bg`, `child_bg`, `popup_bg`, `menu_bg` | Fonds des fenêtres, zones filles, menus contextuels, barre de menus. |
| `border` | Bordures et séparateurs. |
| `frame`, `frame_hovered`, `frame_active` | Champs de saisie et listes déroulantes. |
| `accent`, `accent_hovered`, `accent_active` | Boutons ; `accent_hovered` colore aussi les onglets survolés. |
| `header`, `header_hovered`, `header_active` | En-têtes repliables et lignes sélectionnées. |
| `tab`, `tab_selected` | Onglets. |
| `check_mark`, `slider_grab` | Coches, poignées de curseur. |
| `rounding`, `scrollbar_rounding` | Rayon des coins en pixels. |
| `frame_padding`, `item_spacing`, `scrollbar_size` | Espacements en pixels. |

`void apply_theme(const Theme&)` : l'applique au style ImGui courant après retour au style sombre d'ImGui. `run()` l'appelle avec `Config::theme` ; l'appeler à nouveau pour changer en cours d'exécution. Les couleurs non nommées gardent les valeurs sombres d'ImGui.

## `struct Config`
| Champ | Rôle |
|---|---|
| `title`, `width`, `height` | Fenêtre. |
| `ini_file` | Fichier de disposition ImGui ; vide = aucun. |
| `theme` | L'apparence, voir `Theme`. |
| `fonts` | Polices à charger ; la première chargée est celle par défaut. Vide = police intégrée d'ImGui. |
| `glyph_ranges` | Paires `ImWchar` terminées par 0 ; null = latin, latin étendu, ponctuation, flèches, maths, filets, symboles. Doit survivre à `run`. |
| `cjk` | Fusionne les polices système chinois/japonais/coréen derrière chaque police (vrai par défaut). |
| `clear_color` | Fond RGBA. |
| `script` | Chemin du script de test ; vide = interactif. |
| `log` | Destination des diagnostics ; null = stderr. |

## `void parse_args(int argc, char** argv, Config&, std::vector<std::string>& rest)`
Lit `--script FICHIER`, `--width N`, `--height N` ; les autres arguments vont dans `rest`.

## `class Window`
- `GLFWwindow* handle() const`
- `ImFont* font(const std::string& name) const` : null si non chargée.
- `bool screenshot(const std::string& png_path) const` : le framebuffer courant ; à appeler pendant une image.

## `class Application`
- `virtual void frame() = 0` : construit l'interface, entre `NewFrame` et `Render`.
- `virtual bool command(const std::vector<std::string>& args)` : commande de script inconnue de la bibliothèque ; `args[0]` est la commande. Retourner faux si inconnue (le pilote affiche `unknown command`).

## `int run(const Config&, const Factory&)`
`Factory = std::function<std::unique_ptr<Application>(Window&)>`. Crée la fenêtre et le contexte ImGui, charge les polices, appelle la fabrique (résultat nul : arrêt avec le code 1), boucle jusqu'à la fermeture de la fenêtre ou `quit`, détruit l'application avant le contexte. Retourne le code de sortie du processus.

## Couche plateforme
En-tête : `include/imgui_app_platform.h`, espace de noms `imgui_app::platform`. Chemins en UTF-8 ; les résultats utilisent des barres obliques. Rien ne lève d'exception.

| Fonction | Effet |
|---|---|
| `executable_folder()` | Dossier de l'exécutable. |
| `data_folder(app_name)` | Dossier des réglages, journaux, caches ; créé s'il manque. Windows : `data` à côté de l'exécutable. Linux : `$XDG_DATA_HOME` ou `~/.local/share`, puis `app_name` en minuscules. macOS : `~/Library/Application Support/<app_name>`. |
| `combine(a, b)`, `file_name(p)`, `parent_path(p)` | Calculs de chemins ; `combine` accepte un côté vide. |
| `exists(p)`, `is_directory(p)`, `make_directories(p)` | Existence ; test de dossier ; création d'un dossier et de ses parents. |
| `list_files(dossier)` | Noms des fichiers ordinaires d'un dossier, triés par nom. |
| `remove_files(dossier, préfixe, suffixe)`, `count_files(...)` | Supprime ou compte les fichiers dont le nom commence et finit ainsi. |
| `read_text(path, text)` | Texte UTF-8 avec sauts LF (BOM retiré, CR supprimés). |
| `write_text(path, text)` | UTF-8 sans BOM ; dossiers parents créés. |
| `split_lines(text)` | Lignes sur LF. |
| `run(commande, dossier, output)` | Lance une commande sans fenêtre et attend ; `output` reçoit stdout et stderr ; retourne le code de sortie, -1 si le lancement échoue. Linux et macOS passent par le shell : protéger les arguments. |
| `open_file_dialog(filtre)` | `filtre` = paires (nom, motifs) terminées chacune par un NUL, l'ensemble par un second NUL (`"Markdown\0*.md;*.txt\0"`). Windows : dialogue système ; Linux : zenity, sinon kdialog ; macOS : osascript. Retourne "" si annulé ou indisponible. |
| `save_file_dialog(filtre, nom_propose)` | Dialogue pour choisir où écrire un fichier (même filtre et mêmes programmes que `open_file_dialog`) ; le fichier n'est pas créé. Retourne "" si annulé ou indisponible. |
| `open_folder_dialog()` | Choix d'un dossier (Windows : boîte de dialogue système ; Linux : zenity, sinon kdialog ; macOS : osascript). "" si annulé ou indisponible. |

## Script de test
Une commande par ligne, `#` commence un commentaire. Le script est joué à raison d'une action par image.

| Commande | Effet |
|---|---|
| `wait N` | N images sans action. |
| `move X Y` | Souris en (X, Y). |
| `click X Y [n]` / `rclick X Y` | Clic gauche / droit. |
| `drag X1 Y1 X2 Y2` | Glisser (bouton gauche). |
| `type TEXTE` | Saisie de texte (UTF-8). |
| `key NOM [ctrl] [shift] [alt]` | Touche : `a`-`z`, `0`-`9`, `f1`-`f12`, `enter`, `backspace`, `delete`, `tab`, `escape`, flèches, `home`, `end`, `pageup`, `pagedown`, `space`, `minus`, `equal`, `kpadd`, `kpsub`. |
| `wheel DY` | Molette. |
| `shot FICHIER.png` | Capture une fois l'image dessinée. |
| `log TEXTE` | Affiche TEXTE. |
| `quit` | Termine la boucle. |
| autre | `Application::command` ; un mot entre guillemets (`"a b"`) garde ses espaces. |

À la fin du script la boucle s'arrête. Coordonnées en pixels de la fenêtre.
