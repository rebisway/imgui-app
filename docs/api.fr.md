# API

Exemples et captures : [guide](guide.fr.md).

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
| `light` | Les couleurs que le thème ne nomme pas (texte...) viennent du style clair d'ImGui. `Theme::light_theme()` donne un thème clair au même accent. |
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
| `scene` | L'application dessine une scène (`Application::scene`) : seules les API graphiques qui le peuvent sont essayées. |
| `renderer` | API graphique : `Auto` (défaut), `OpenGL`, `Vulkan` ; voir plus bas. |
| `graphics_card` | Vulkan : une des `render::device_names()` ; vide ou absente : la plus puissante. |
| `log` | Destination des diagnostics ; null = stderr. |

## `void parse_args(int argc, char** argv, Config&, std::vector<std::string>& rest)`
Lit `--script FICHIER`, `--width N`, `--height N`, `--renderer NOM` ; les autres arguments vont dans `rest`.

## `class Window`
- `GLFWwindow* handle() const`
- `ImFont* font(const std::string& name) const` : null si non chargée.
- `bool screenshot(const std::string& png_path) const` : le framebuffer courant ; à appeler pendant une image.
- `void draw_now(build, clear)` : construit, dessine et affiche une image tout de suite, hors de la boucle (écran de démarrage pendant le chargement) ; `build` s'exécute entre `NewFrame` et `Render`, `clear` est une couleur RGBA. Les événements ne sont pas lus.

## `class SecondWindow`
Une seconde fenêtre (écran présentateur sur un autre moniteur) avec son propre contexte ImGui, qui partage les polices de la principale, et son propre contexte graphique, qui partage les textures. Ses entrées (souris, touches) sont celles de cette fenêtre : les lire dans `build`.
- `bool open(const Window& main, titre, int monitor = -1, largeur = 1280, hauteur = 720)` : `monitor >= 0` la place sur ce moniteur, agrandie ; -1 = à côté de la principale. Faux si elle ne peut être créée.
- `void close()`, `bool is_open()`, `bool close_requested()` (l'utilisateur l'a fermée : appeler `close()`).
- `void frame(build)` : depuis `Application::frame()` ; exécute `build` entre `NewFrame` et `Render` de cette fenêtre, puis l'affiche.
- `bool screenshot(png_path)` : prise à la prochaine `frame()`.
- `void set_style(const ImGuiStyle&)` : par exemple après `apply_theme()` ; appliqué à la prochaine `frame()`.
- `static int monitor_count()`.

## `class Application`
- `virtual void frame() = 0` : construit l'interface, entre `NewFrame` et `Render`.
- `virtual void scene(scene::Context&)` : dessine la scène derrière l'interface (`Config::scene`), après `frame()` ; voir Couche scène.
- Événements de la fenêtre, donnés après qu'ImGui les a vus (`io.WantCaptureMouse` est à jour) : `on_framebuffer_size(l, h)`, `on_cursor_pos(x, y)`, `on_mouse_button(bouton, action, mods)`, `on_scroll(dx, dy)`, `on_cursor_enter(entré)`, `on_key(touche, scancode, action, mods)`, `on_char(codepoint)`, `on_drop(chemins)`.
- `virtual bool close_requested()` : la fenêtre doit se fermer ; retourner faux la garde ouverte (vrai par défaut).
- `virtual bool background()` : travail fait après chaque image puis, tant qu'il retourne vrai, toutes les millisecondes jusqu'à la suivante (la boucle n'attend alors pas la synchronisation verticale).
- `virtual void before_frame()` / `after_draw()` : après la lecture des événements et avant le début de l'image / une fois l'image dessinée et pas encore affichée (on peut y relire l'image).
- `virtual void closing()` : la boucle est finie, la fenêtre et le contexte existent encore.
- `virtual bool command(const std::vector<std::string>& args)` : commande de script inconnue de la bibliothèque ; `args[0]` est la commande. Retourner faux si inconnue (le pilote affiche `unknown command`).

## `int run(const Config&, const Factory&)`
`Factory = std::function<std::unique_ptr<Application>(Window&)>`. Crée la fenêtre et le contexte ImGui, charge les polices, appelle la fabrique (résultat nul : arrêt avec le code 1), boucle jusqu'à la fermeture de la fenêtre ou `quit`, détruit l'application avant le contexte. Retourne le code de sortie du processus.

## API graphique et couche de dessin
En-tête : `include/imgui_app_render.h`, espace de noms `imgui_app::render`. L'application n'appelle jamais OpenGL ni Vulkan : textures, dessin hors écran et lecture de la fenêtre passent par ces fonctions, qui agissent sur la fenêtre principale de `run()` et appartiennent au thread de la boucle.

**Choix de l'API.** `Config::renderer` (`Auto`, `OpenGL`, `Vulkan`), `--renderer auto|opengl|vulkan`, ou la variable d'environnement `IMGUI_APP_RENDERER` (elle l'emporte sur la configuration). `Auto` essaie Vulkan, puis OpenGL. Un choix qui ne démarre pas (pas de pilote, pas de carte adaptée) retombe sur OpenGL et le signale par `Config::log` : le programme a toujours une fenêtre. Vulkan est chargé à l'exécution (volk) : un système qui n'en a pas n'a rien à installer. L'option de compilation `IMGUI_APP_VULKAN` (CMake, ON par défaut) écarte le backend Vulkan. Sur macOS, Vulkan passe par MoltenVK, à installer ou à livrer sous le nom `libvulkan.dylib` / `libMoltenVK.dylib`.

| Fonction | Rôle |
|---|---|
| `const char* api_name()` | `"OpenGL"` ou `"Vulkan"`. |
| `std::string device_name()` | La carte graphique et son pilote, tels que l'API les nomme. |
| `std::vector<std::string> device_names()` | Les cartes capables de dessiner les fenêtres, pour `Config::graphics_card` ; vide pour OpenGL. |
| `void set_vsync(bool)` | Attendre le balayage vertical (par défaut) ou dessiner au plus vite. |
| `ImTextureID create_texture(l, h, Format, mipmaps, opaque, pixels = nullptr, stride = 0)` | Une texture de pixels de 4 octets, lignes du haut vers le bas (`RGBA` ou `BGRA`) ; `stride` en pixels, 0 = `l` ; `pixels` nul = vide, à remplir par `update_texture`. `mipmaps` : les tailles réduites sont construites ; `opaque` : alpha ignoré. Retourne 0 en cas d'échec. |
| `void update_texture(texture, l, h, Format, pixels, stride = 0)` | Remplace toute l'image (même taille, même format). |
| `void destroy_texture(texture)` | À libérer avant la fin de `run()` (détruire d'abord l'application). |
| `std::unique_ptr<Target> create_target(l, h, floating = false)` | Une image dessinée hors écran ; `floating` : flottants de 16 bits, écrits par `shade` et relus par `read_floats`. |
| `bool read_window(rgba, l, h)` | La fenêtre principale telle qu'elle vient d'être dessinée, RGBA, lignes du haut vers le bas. En Vulkan l'image est redessinée hors écran. |

### `class Target`
| Fonction | Rôle |
|---|---|
| `bool valid()` | Faux si la cible n'a pas pu être créée. |
| `void draw(ImDrawData*)` | Dessine des données ImGui, sur fond noir. Elles sont disposées pour la taille de la cible, échelle 1 ; construites à la main, elles n'ont pas besoin d'`OwnerViewport`. |
| `void shade(shader, params, images = nullptr, count = 0)` | Dessine un shader sur toute la cible. |
| `void draw_mesh(shader, mesh, params, clear, images = nullptr, count = 0, samples = 1)` | Dessine un maillage sur la couleur `clear` (RGBA), parties cachées retirées. `samples` par pixel (1, 2, 4 ou 8) lissent les bords. |
| `void draw_meshes(shader, draws, draw_count, clear, images = nullptr, count = 0, samples = 1, shadow = nullptr)` | Plusieurs maillages avec une seule profondeur ; le shader et les images sont communs à tous. `samples` comme pour `draw_mesh`. `shadow`, facultatif, est un `Shadow` : ce que voit une lumière, dessiné avant pour `sunlight()`. |
| `bool read(rgba)` | Les pixels, RGBA, lignes du haut vers le bas. |
| `bool read_floats(rgba)` | Les valeurs d'une cible flottante. |
| `texture()`, `uv0()`, `uv1()` | Pour l'afficher à l'endroit avec `Image` ou `AddImage`, ou la donner à un autre shader. |

Un identifiant de texture fait 64 bits (un nom OpenGL, un descripteur Vulkan) : le garder en `ImTextureID`, jamais en `unsigned`.

### Shaders
| Fonction | Rôle |
|---|---|
| `Shader create_shader(source, &error)` | GLSL qui définit `vec4 shade(vec2 uv)`. 0 et le journal du compilateur en cas d'échec. |
| `Shader create_mesh_shader(source, &error, move = "")` | GLSL qui définit `vec4 shade(vec3 position, vec3 normal, vec2 uv)`, pour `draw_mesh` et `draw_meshes`. La source d'un maillage peut appeler `float sunlight()`, 0 dans les ombres d'un `Shadow` et 1 à la lumière. `move`, facultatif, est du GLSL qui définit `vec3 move(vec3 position, vec3 normal, vec2 uv, vec3 at)` : il déplace chaque sommet, `at` étant la place de sa copie. |
| `void destroy_shader(shader)` | Pour les deux sortes. |
| `void set_shader_cache(dossier)` | Vulkan : garde les shaders compilés dans ce dossier ; vide = aucun cache. |

Un shader lit `param[0]` à `param[7]` (`shader_params` = 32 flottants) et `image0` à `image3` ; une image absente se lit en noir. Pour un maillage, `param[4]` à `param[7]` sont les colonnes de la matrice vers l'espace de découpe (y = -1 en haut, z de 0 à 1).

### Maillages
| Type ou fonction | Rôle |
|---|---|
| `struct Vertex` | `position[3]`, `normal[3]`, `uv[2]`. |
| `struct Instance` | Une copie : `at[3]`, `scale`, `turn[4]` (quaternion unitaire x, y, z, w). |
| `Mesh create_mesh(vertices, count, instances = nullptr, instance_count = 0, indices = nullptr, index_count = 0)` | Des triangles, trois sommets chacun ; sans copies, dessiné une fois. Avec `indices` (32 bits), trois par triangle, les sommets partagés sont donnés une fois. |
| `void destroy_mesh(mesh)` | |
| `int max_samples()` | Le plus d'échantillons par pixel de `draw_mesh` et `draw_meshes` : 1, 2, 4 ou 8 ; au-delà, on s'y ramène. |
| `bool has_instances()` | Si les copies peuvent avoir leur propre tampon (Vulkan). |
| `Instances create_instances(capacity)` | Ce tampon ; 0 ailleurs. |
| `void update_instances(instances, data, count)` | Remplace les `count` premières copies. |
| `void destroy_instances(instances)` | |

`struct MeshDraw`, un maillage de `draw_meshes` :
| Champ | Rôle |
|---|---|
| `mesh`, `params` | Le maillage, et les 32 flottants que lit son shader. |
| `instances`, `instance_count` | Copies dessinées à la place de celles du maillage. |
| `places` | Ou copies placées par un shader de calcul : une liste de valeurs avec une `Instance` par copie. |
| `blend` | Mêlé à ce qui est derrière selon l'alpha du shader, sans rien cacher : à donner en dernier, du plus lointain au plus proche. |

`struct Shadow`, Vulkan seulement (`has_shadows()`) :
| Champ | Rôle |
|---|---|
| `draws`, `count` | Ce qui porte des ombres ; `params[16]` à `[31]` sont sa matrice vers l'espace de découpe de la lumière. |
| `size` | Pixels d'un côté de l'image de la lumière. |
| `rows[3]` | De (x, y, w, 1) de l'espace de découpe de la scène vers cette image : x et y, puis la profondeur, de 0 à 1. |
| `bias` | Profondeur sous laquelle une surface ne s'ombre pas elle-même. |

### Calcul
Vulkan ; ailleurs, ces fonctions ne font rien ou renvoient 0.
| Fonction | Rôle |
|---|---|
| `bool has_compute()` | Si la carte sait calculer. |
| `Storage create_storage(floats, data = nullptr)` | Valeurs gardées sur la carte ; `floats` est un multiple de 4 ; des zéros sans `data`. |
| `void update_storage(storage, data, floats)` | Remplace les premières valeurs, avant le prochain `compute`. |
| `void request_storage(storage)` | Demande les valeurs, à prendre une fois fini le prochain `compute` qui les utilise. |
| `bool read_storage(storage, data)` | Les dernières valeurs arrivées ; faux s'il n'y en a pas de nouvelles. |
| `void destroy_storage(storage)` | |
| `ComputeShader create_compute_shader(source, &error)` | GLSL qui définit `void compute(uint i)` ; il lit et écrit `buffer0` à `buffer3`, des tableaux de `vec4`. |
| `bool compute(shader, params, buffers, buffer_count, count)` | Le lance pour `i` de 0 à `count`, sans attendre ; les tampons sont tous différents. `param[0].y` vaut `count`. |
| `void destroy_compute_shader(shader)` | |

## Couche scène
En-têtes : `include/imgui_app_scene.h`, `include/imgui_app_buffer.h`, espace de noms `imgui_app::scene`. L'application dessine son propre contenu 2D et 3D derrière l'interface, identique quelle que soit l'API graphique : les objets sont créés d'avance, l'image les lie et dessine. Activer `Config::scene` ; le travail se fait dans `Application::scene(Context&)`, sur le thread de la boucle.

- **Shaders** : `create_program(sommets, fragments, &erreur)` prend du GLSL Vulkan (`#version 450` ; le backend OpenGL l'adapte). Entrées de sommet avec `location` ; un bloc uniforme `layout(set = 0, binding = 0, std140)` ; textures `layout(set = 1, binding = N) uniform sampler2D` ; l'indice du sommet est `gl_VertexIndex`. Retourne 0 et le journal du compilateur en cas d'échec. Sous Vulkan, les shaders sont compilés par glslang (`IMGUI_APP_GLSLANG`).
- **Pipelines** : `create_pipeline(PipelineDesc)` : `program`, `primitive` (`Points`, `Lines`, `LineStrip`, `Triangles`, `TriangleStrip`), `attributes` (`location`, `type`, `offset`), `stride`, `blend`, `depth_test`, `depth_write`. Créé une fois, lié souvent.
- **Tampons** : `create_buffer`, `update_buffer`, `destroy_buffer` ; ou les objets `VertexBuffer` et `IndexBuffer` (16 ou 32 bits), qui se libèrent seuls, prennent un `std::span` de tout type et, avec `Usage::Dynamic`, grandissent au besoin.
- **Textures** : `create_texture(l, h, TextureFormat::RGBA8 | R32F, Filter, Wrap, mipmaps, données)` retourne un `ImTextureID`, utilisable par ImGui (`AddImage`) et par les shaders ; `update_texture` remplace un rectangle (`row_length` pour une partie d'une carte plus large) ; `destroy_texture`.
- **`Context`** (valide pendant `scene()` seulement) : `width()`, `height()`, `viewport(x, y, l, h)` (origine en bas à gauche), `clear_depth()`, `clear_color(r, g, b, a)`, `bind_pipeline`, `set_uniforms` / `uniforms(struct)` (std140, 4096 octets au plus), `bind_texture(binding, texture)`, `draw(tampon, premier, nombre)`, `draw_with(tampon, primitive, premier, nombre, DrawOptions)` (change la primitive ou `blend` / `depth_test` / `depth_write` pour un seul dessin), `draw_vertices(nombre)` (depuis `gl_VertexIndex`), `submit(DrawCall)`.
- **Sommets d'une image** : `Context::stream(span)` copie des sommets dans un tampon de la bibliothèque, valide jusqu'à la fin de l'image : rien à garder. Dessinés avec `draw(context, plage)` ou `draw_indexed(context, plage, indices)`.
- **Dessins indexés** : `draw_indexed(context, sommets, indices, primitive, premier, nombre)`.

`example/scene_test.cpp` exerce le tout ; l'image doit être identique sous OpenGL et sous Vulkan.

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
| `click X Y [n] [mods]` / `rclick X Y [mods]` | Clic gauche / droit. |
| `drag X1 Y1 X2 Y2 [mods]` | Glisser (bouton gauche). `mods` : `ctrl`, `shift`, `alt`. |
| `type TEXTE` | Saisie de texte (UTF-8). |
| `key NOM [ctrl] [shift] [alt]` | Touche : `a`-`z`, `0`-`9`, `f1`-`f12`, `enter`, `backspace`, `delete`, `tab`, `escape`, flèches, `home`, `end`, `pageup`, `pagedown`, `space`, `minus`, `equal`, `kpadd`, `kpsub`. |
| `wheel DY` | Molette. |
| `shot FICHIER.png` | Capture une fois l'image dessinée. |
| `log TEXTE` | Affiche TEXTE. |
| `quit` | Termine la boucle. |
| autre | `Application::command` ; un mot entre guillemets (`"a b"`) garde ses espaces. |

`Application::command_pending` fait rejouer la commande à l’image suivante ; `Application::command_error` donne la raison d’un échec, affichée avec le numéro de ligne.

À la fin du script la boucle s'arrête. Coordonnées en pixels de la fenêtre.
