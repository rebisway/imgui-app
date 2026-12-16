# imgui-app

Tout ce qu'une application de bureau [Dear ImGui](https://github.com/ocornut/imgui) demande hors de son interface : fenêtre, contexte OpenGL, polices (avec repli CJK), boucle principale, captures d'écran et pilote par script pour tester l'interface comme un utilisateur.

English: [README.md](README.md) · API : [docs/api.fr.md](docs/api.fr.md)

![Rondo, un logiciel de présentation construit sur imgui-app](docs/images/rondo.png)

*[Rondo](https://github.com/rebisway/rondo), un logiciel de présentation construit sur imgui-app : fenêtre principale, écran présentateur sur un second moniteur, thèmes clair et sombre, captures faites par le pilote de script.*

- Windows, Linux, macOS (GLFW ; Vulkan si le système l'a, sinon OpenGL 3.3, 3.2 core compatible avant sur macOS).
- Compile Dear ImGui et ses backends GLFW/OpenGL3 : une seule cible à lier.
- Polices : plusieurs polices nommées, un second fichier fusionné derrière chacune, polices CJK du système fusionnées automatiquement.
- Thème : une structure de couleurs et de mesures (sombre, arrondi, avec une couleur d'accent), appliquée au démarrage ou à tout moment.
- Couche plateforme (`imgui_app_platform.h`) : dossiers de l'exécutable et des données, chemins et fichiers texte UTF-8, processus fils masqué, dialogue de fichier.
- Pilote de test : un script texte joue souris, touches, attentes, captures et commandes de l'application.

## Compilation

Il faut CMake 3.16+ et un compilateur C++20. Dear ImGui 1.92.1 est fourni (`third/imgui`, avec les seuls backends GLFW, OpenGL 3 et Vulkan), ainsi
que Vulkan-Headers et volk (`third/vulkan`, `third/volk` ; la bibliothèque Vulkan elle-même est chargée à l'exécution), l'allocateur de mémoire VMA (`third/vma`, MIT), ainsi que GLFW 3.3 pour Windows (`third/glfw` : en-têtes et bibliothèque compilée pour Visual Studio x64). Sous Linux et macOS, GLFW 3.3+ vient
du paquet du système.

```cmake
add_subdirectory(third/imgui-app imgui-app)
target_link_libraries(app PRIVATE imgui_app)
```

`IMGUI_APP_IMGUI_DIR` (dossier contenant `imgui.cpp` et `backends/`) et `IMGUI_APP_GLFW_DIR` (Windows : `include/GLFW` et
`lib-vc-x64/glfw3.lib`) permettent d'utiliser d'autres copies. L'application ne doit pas recompiler Dear ImGui : il vient avec la cible.

L'exemple : `cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON`, puis `imgui_app_example --script example/demo.txt`.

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

## Licence

MIT (voir [LICENSE](LICENSE)). Dear ImGui est sous MIT (`third/imgui/LICENSE.txt`), GLFW sous zlib (notice en tête de `glfw3.h`).
