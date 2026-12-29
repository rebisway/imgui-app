# imgui-app

Tout ce qu'une application de bureau [Dear ImGui](https://github.com/ocornut/imgui) demande hors de son interface : fenêtre, contexte graphique (Vulkan ou OpenGL), polices (avec repli CJK), boucle principale, captures d'écran et pilote par script pour tester l'interface comme un utilisateur.

English: [README.md](README.md) · [Guide](docs/guide.fr.md) · [API](docs/api.fr.md)

| Evisto | Binote |
| --- | --- |
| ![Evisto](docs/images/evisto.png) | ![Binote](docs/images/binote.png) |

*Evisto, un logiciel de présentation, et Binote, un éditeur de texte suivi en double vue : tous deux construits sur imgui-app, captures faites par le pilote de script.*

- Windows, Linux, macOS (GLFW). API graphique choisie au démarrage : Vulkan si le système l'a (chargé à l'exécution), sinon OpenGL 3.3 (3.2 core compatible avant sur macOS) ; le programme obtient toujours une fenêtre.
- Compile Dear ImGui et ses backends GLFW, OpenGL 3 et Vulkan : une seule cible à lier.
- Polices : plusieurs polices nommées, un second fichier fusionné derrière chacune, polices CJK du système fusionnées automatiquement.
- Thème : une structure de couleurs et de mesures (sombre ou clair, arrondi, avec une couleur d'accent), appliquée au démarrage ou à tout moment.
- Points d'entrée de l'application : événements de la fenêtre (taille, souris, touches, caractères, dépôt de fichiers), veto de fermeture, travail de fond, avant et après chaque image.
- Couche de dessin (`imgui_app_render.h`) : textures, cibles hors écran, shaders de fragments, maillages et leurs copies, lecture de la fenêtre, identique sur les deux API ; shaders de calcul avec Vulkan.
- Couche scène (`imgui_app_scene.h`, `imgui_app_buffer.h`) : l'application dessine son propre contenu 2D et 3D derrière l'interface avec des shaders GLSL, des pipelines, des tampons de sommets et d'indices, des textures ; une seule source pour OpenGL et Vulkan.
- Seconde fenêtre (`SecondWindow`) : écran présentateur sur un autre moniteur, avec son propre contexte ImGui.
- Couche plateforme (`imgui_app_platform.h`) : dossiers de l'exécutable et des données, chemins et fichiers texte UTF-8, processus fils masqué, dialogues d'ouverture, d'enregistrement et de dossier.
- Pilote de test : un script texte joue souris, touches, attentes, captures et commandes de l'application.

## Compilation

Il faut CMake 3.16+ et un compilateur C++20. Fournis : Dear ImGui 1.92.1 (`third/imgui` : backends GLFW, OpenGL 3 et Vulkan seulement), Vulkan-Headers et volk (`third/vulkan`, `third/volk`), l'allocateur de mémoire VMA (`third/vma`, MIT) et, pour Windows, GLFW 3.3 (`third/glfw` : en-têtes et bibliothèque compilée pour Visual Studio x64). Sous Linux et macOS, GLFW 3.3+ vient du paquet du système ; sous macOS, Vulkan passe par MoltenVK s'il est installé.

```cmake
add_subdirectory(third/imgui-app imgui-app)
target_link_libraries(app PRIVATE imgui_app)
```

`IMGUI_APP_IMGUI_DIR` (dossier contenant `imgui.cpp` et `backends/`) et `IMGUI_APP_GLFW_DIR` (Windows : `include/GLFW` et `lib-vc-x64/glfw3.lib`) permettent d'utiliser d'autres copies. L'application ne doit pas recompiler Dear ImGui : il vient avec la cible.

| Option CMake | Défaut | Effet |
| --- | --- | --- |
| `IMGUI_APP_VULKAN` | ON | Compile le backend Vulkan ; OFF = OpenGL seul. |
| `IMGUI_APP_GLSLANG` | ON | Télécharge et compile glslang (git et réseau à la configuration) pour compiler les shaders de la couche scène en SPIR-V ; OFF = la couche scène n'existe qu'en OpenGL. |
| `IMGUI_APP_EXAMPLE` | OFF | Compile les programmes de `example/`. |

L'exemple : `cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON`, puis `imgui_app_example --script example/demo.txt`. L'API se choisit avec `--renderer auto|opengl|vulkan` ou `IMGUI_APP_RENDERER` ; `imgui_app_scene_test --script example/scene_test.txt` dessine la même scène sur les deux.

## Exemples

| [Shader](docs/guide.fr.md#une-image-et-un-shader) | [Vagues](docs/guide.fr.md#garder-des-valeurs-dune-image-à-lautre) | [Maillages](docs/guide.fr.md#des-maillages-et-leurs-copies) | [Calcul](docs/guide.fr.md#calculer-sur-la-carte-graphique) |
| --- | --- | --- | --- |
| ![shader](docs/images/shader.png) | ![feedback](docs/images/feedback.png) | ![mesh](docs/images/mesh.png) | ![compute](docs/images/compute.png) |

## Utilisation

L'exemple (`example/main.cpp`) : une fenêtre, un bouton, un compteur, joué par `example/demo.txt`.

![L'exemple](docs/images/example.png)

```cpp
#include "imgui_app.h"

class MyApp : public imgui_app::Application
{
public:
    explicit MyApp(imgui_app::Window& w) : _ui(w.font("ui")) {}
    void frame() override { ImGui::Begin("Hello"); ImGui::Text("Hi"); ImGui::End(); }
    bool command(const std::vector<std::string>& a) override { return false; }   // commandes de script
    // autres surcharges : scene(), on_key(), on_drop(), close_requested(), background(), before_frame()...
private:
    ImFont* _ui;
};

int main(int argc, char** argv)
{
    imgui_app::Config config;
    config.title = "Mon app";
    config.fonts = { { "ui", "fonts/Roboto-Medium.ttf", 16.0f, "fonts/DejaVuSans.ttf" } };
    std::vector<std::string> rest;                                              // arguments hors options
    imgui_app::parse_args(argc, argv, config, rest);
    return imgui_app::run(config, [](imgui_app::Window& w) { return std::make_unique<MyApp>(w); });
}
```

## Limites

- Une fenêtre principale ; `SecondWindow` en ajoute une autre (écran présentateur...), avec son propre contexte ImGui qui partage les polices.
- Docking et multi-viewport non activés.
- Les couches de dessin et de scène agissent sur la fenêtre principale et appartiennent au thread de la boucle.

## Licence

MIT (voir [LICENSE](LICENSE)). Dear ImGui est sous MIT (`third/imgui/LICENSE.txt`), GLFW sous zlib (notice en tête de `glfw3.h`).
