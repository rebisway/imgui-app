# Guide

De la première fenêtre au calcul sur la carte graphique, un exemple à la fois. Chaque exemple complet est dans `example/` ; les signatures sont dans la [référence](api.fr.md).

*English: [guide.md](guide.md).*

1. [Première fenêtre](#première-fenêtre)
2. [Thème, polices et fichiers](#thème-polices-et-fichiers)
3. [Une image et un shader](#une-image-et-un-shader)
4. [Garder des valeurs d’une image à l’autre](#garder-des-valeurs-dune-image-à-lautre)
5. [Des maillages et leurs copies](#des-maillages-et-leurs-copies)
6. [Calculer sur la carte graphique](#calculer-sur-la-carte-graphique)
7. [Une scène derrière l’interface](#une-scène-derrière-linterface)
8. [Une seconde fenêtre](#une-seconde-fenêtre)
9. [Travailler en arrière-plan](#travailler-en-arrière-plan)
10. [Tester l’interface par script](#tester-linterface-par-script)

Pour compiler tous les exemples :

```sh
cmake -S . -B build -DIMGUI_APP_EXAMPLE=ON
cmake --build build --config Release
```

## Première fenêtre

Une application est un objet dérivé de `Application`. `frame()` construit l’interface à chaque image, avec les fonctions habituelles de Dear ImGui.

```cpp
#include "imgui_app.h"

class Hello : public imgui_app::Application
{
public:
	void frame() override
	{
		ImGui::Begin("Hello");
		if (ImGui::Button("Count"))
			_count++;
		ImGui::Text("Clicked %d times", _count);
		ImGui::End();
	}

private:
	int _count = 0;
};

int main(int argc, char** argv)
{
	imgui_app::Config config;
	config.title = "Hello";
	std::vector<std::string> rest;
	imgui_app::parse_args(argc, argv, config, rest);
	return imgui_app::run(config, [](imgui_app::Window&) { return std::make_unique<Hello>(); });
}
```

`run()` crée la fenêtre, puis l’application, et rend la main à la fermeture. L’application est détruite avant le contexte graphique : son destructeur peut donc libérer ses textures.

Vulkan est choisi s’il est présent, sinon OpenGL. `--renderer opengl` ou `config.renderer` impose l’un des deux.

**F12** affiche ou masque, en haut à droite de la fenêtre, la cadence d’affichage et la carte graphique.

## Thème, polices et fichiers

![Une liste de fichiers avec un titre dans une grande police](images/interface.png)

Les polices se déclarent dans la configuration, chacune avec un nom :

```cpp
config.fonts = { { "text", "Roboto-Medium.ttf", 18.0f }, { "title", "Roboto-Medium.ttf", 34.0f } };
```

La première sert par défaut. Les autres se retrouvent par leur nom, puis s’emploient avec `PushFont` :

```cpp
explicit Interface(imgui_app::Window& window) : _title(window.font("title")) {}		// null when the file is missing
```

Le thème se change à tout moment :

```cpp
imgui_app::Theme theme;											// or Theme::light_theme()
theme.accent = ImVec4(0.45f, 0.25f, 0.55f, 1.0f);
theme.rounding = 8.0f;
imgui_app::apply_theme(theme);
```

`imgui_app_platform.h` ouvre les dialogues du système et lit les fichiers texte. Les fichiers déposés sur la fenêtre arrivent dans `on_drop` :

```cpp
if (ImGui::Button("Open..."))
	if (const std::string path = imgui_app::platform::open_file_dialog("Text\0*.txt;*.md\0All files\0*.*\0"); !path.empty())
		_files.push_back(path);
```

```cpp
void on_drop(const std::vector<std::string>& paths) override { _files.insert(_files.end(), paths.begin(), paths.end()); }
```

Exemple complet : [`interface.cpp`](../example/interface.cpp).

## Une image et un shader

![Un damier, et le même damier ondulé par un shader](images/shader.png)

Une texture vient de pixels de 4 octets, lignes depuis le haut. Une *cible* est une image dessinée hors de l’écran. Un shader est une fonction GLSL `shade`, appelée pour chaque pixel de la cible :

```glsl
vec4 shade(vec2 uv)
{
	float time = param[0].x, strength = param[0].y;
	vec2 wave = strength * vec2(sin(uv.y * 20.0 + time), cos(uv.x * 20.0 + time));
	vec3 color = texture(image0, uv + wave).rgb;
	return vec4(color * (1.2 - length(uv - 0.5)), 1.0);
}
```

```cpp
_texture = render::create_texture(size, size, render::Format::RGBA, true, true, pixels.data());
_target = render::create_target(400, 400);
_shader = render::create_shader(source, &_error);
```

À chaque image, le shader remplit la cible, puis l’interface montre la cible comme une image :

```cpp
const float params[render::shader_params] = { (float)ImGui::GetTime(), _strength };
_target->shade(_shader, params, &_texture, 1);
ImGui::Image(_target->texture(), ImVec2(400, 400), _target->uv0(), _target->uv1());
```

| Dans le shader | Valeur |
|---|---|
| `uv` | position, de (0, 0) en haut à gauche à (1, 1) en bas à droite |
| `param[0]` à `param[7]` | huit `vec4`, donc 32 nombres donnés à chaque dessin |
| `image0` à `image3` | les textures données à chaque dessin |

- `create_shader` renvoie 0 si la source ne compile pas ; `error` donne alors les lignes en cause.
- `uv0()` et `uv1()` montrent l’image à l’endroit sur les deux API.
- `target->read(pixels)` relit l’image, pour l’enregistrer par exemple.
- `set_shader_cache(dossier)` garde les shaders compilés, et accélère le démarrage suivant avec Vulkan.

Exemple complet : [`shader.cpp`](../example/shader.cpp).

## Garder des valeurs d’une image à l’autre

![Deux gouttes et leurs vagues](images/feedback.png)

Une cible *flottante* garde quatre nombres par pixel au lieu d’une couleur. Avec deux cibles, un shader écrit l’état suivant dans l’une en lisant l’état présent dans l’autre, puis elles échangent leurs rôles : vagues, chaleur, automates.

```cpp
_now = render::create_target(size, size, true);
_next = render::create_target(size, size, true);
```

```cpp
const ImTextureID before = _now->texture();
_next->shade(_step, params, &before, 1);
std::swap(_now, _next);
const ImTextureID now = _now->texture();
_picture->shade(_show, params, &now, 1);
```

- Dans le shader, `texelFetch(image0, ivec2(x, y), 0)` lit un pixel exact, sans mélange avec ses voisins.
- `read_floats` relit les valeurs.
- Un second shader, `_show`, change ces valeurs en couleurs.

Exemple complet : [`feedback.cpp`](../example/feedback.cpp).

## Des maillages et leurs copies

![Quatre cents cubes en vagues et un grand cube orange](images/mesh.png)

Un maillage est une liste de triangles : trois sommets chacun, avec position, normale et `uv`. Son shader reçoit ces trois valeurs :

```glsl
vec4 shade(vec3 position, vec3 normal, vec2 uv)
{
	float light = 0.35 + 0.65 * max(dot(normalize(normal), normalize(vec3(0.4, 0.8, -0.5))), 0.0);
	float edge = step(0.04, min(min(uv.x, uv.y), min(1.0 - uv.x, 1.0 - uv.y)));
	return vec4(param[0].rgb * light * mix(0.6, 1.0, edge), 1.0);
}
```

Le même maillage se dessine en de nombreuses copies, chacune avec sa place, sa taille et sa rotation (un quaternion) :

```cpp
std::vector<render::Instance> copies;
for (int x = 0; x < 20; x++)
	for (int z = 0; z < 20; z++)
	{
		const float half = (float)(x + z) * 0.1f;
		copies.push_back({ { (float)x - 9.5f, std::sin((float)x * 0.6f) + std::cos((float)z * 0.6f) - 1.5f, (float)z - 9.5f }, 0.7f,
			{ 0, std::sin(half), 0, std::cos(half) } });
	}
_field = render::create_mesh(vertices.data(), (int)vertices.size(), copies.data(), (int)copies.size());
```

`draw_meshes` dessine plusieurs maillages dans une cible ; le plus proche cache les autres.

```cpp
render::MeshDraw draws[] = { { _field, { 0.35f, 0.60f, 0.85f } }, { _cube, { 0.95f, 0.65f, 0.25f } } };
for (render::MeshDraw& draw : draws)
	camera(_angle, 9.0f, 16.0f, (float)width / height, &draw.params[16]);
for (int i = 16; i < 28; i++)
	draws[1].params[i] *= 3.0f;							// the cube alone: three times larger
const float background[4] = { 0.08f, 0.09f, 0.12f, 1.0f };
_target->draw_meshes(_shader, draws, 2, background);
```

- `param[0]` à `param[3]` sont libres. `param[4]` à `param[7]` portent la matrice de la caméra, colonne par colonne ; `camera()` de l’exemple la calcule et peut être reprise telle quelle.
- Dans cette matrice, y = -1 est le haut de l’image et z va de 0 (près) à 1 (loin).
- Des copies qui bougent se mettent dans un tampon à part, avec Vulkan : `create_instances(n)`, puis `update_instances` et les champs `instances` et `instance_count` de `MeshDraw`.

Exemple complet : [`mesh.cpp`](../example/mesh.cpp).

## Calculer sur la carte graphique

![Cent mille particules en orbite](images/compute.png)

Avec Vulkan, un shader de calcul lit et écrit des tampons de nombres gardés sur la carte. Il définit `compute(uint i)`, appelée pour chaque `i` :

```glsl
void compute(uint i)
{
	float dt = param[0].x;
	vec2 at = buffer0[2 * i].xy, velocity = buffer1[i].xy;
	float away = length(at) + 0.05;
	velocity -= dt * at / (away * away * away);				// drawn to the centre
	buffer0[2 * i].xy = at + dt * velocity;
	buffer1[i].xy = velocity;
}
```

Un tampon qui contient une `Instance` par copie peut placer directement les copies d’un maillage : les particules ne repassent jamais par le processeur.

```cpp
const float params[render::shader_params] = { std::min(ImGui::GetIO().DeltaTime, 0.02f) };
const render::Storage buffers[] = { _places, _velocities };
render::compute(_move, params, buffers, 2, count);

render::MeshDraw draw{ _mesh };
draw.places = _places;									// the copies stay on the graphics card
draw.instance_count = count;
for (const int i : { 16, 21, 26, 31 })
	draw.params[i] = 1.0f;								// no camera: the identity matrix
```

| Étape | Fonction |
|---|---|
| savoir si c’est possible | `has_compute()` |
| créer un tampon | `create_storage(nombres, valeurs)`, un multiple de 4 nombres |
| lancer | `compute(shader, params, tampons, combien, n)`, qui n’attend pas |
| relire | `request_storage(tampon)`, puis `read_storage(tampon, valeurs)` aux images suivantes, qui renvoie vrai quand les valeurs sont arrivées |

`param[0].y` contient toujours `n` ; les autres nombres sont libres.

Exemple complet : [`compute.cpp`](../example/compute.cpp).

## Une scène derrière l’interface

![Un triangle, un carré et une ligne derrière une fenêtre](images/scene.png)

Pour choisir ses propres sommets, tampons et shaders complets, une application met `config.scene` à vrai et dessine dans `scene()`. La même source GLSL sert à Vulkan et à OpenGL.

```cpp
std::string error;
sc::PipelineDesc desc;
desc.program = sc::create_program(vertex, fragment, &error);
if (!desc.program)
	std::fprintf(stderr, "%s\n", error.c_str());
desc.attributes = { { 0, sc::AttributeType::Vec2, 0 }, { 1, sc::AttributeType::Vec3, 8 } };
desc.stride = 20;
_pipeline = sc::create_pipeline(desc);
static const Vertex vertices[] = { { { -0.5f, -0.5f }, { 1, 0, 0 } }, { { 0.5f, -0.5f }, { 0, 1, 0 } }, { { 0.0f, 0.6f }, { 0, 0, 1 } } };
_buffer.set(std::span<const Vertex>(vertices));
```

```cpp
void scene(imgui_app::scene::Context& context) override
{
	struct Params { float tint[4]; float angle; float pad[3]; };
	context.bind_pipeline(_pipeline);
	context.uniforms(Params{ { 1, 1, 1, 1 }, _count * 0.3f, {} });
	imgui_app::scene::draw(context, _buffer);
	imgui_app::scene::draw_indexed(context, _square, _order);
	// a line made again at each frame: nothing to keep
	const float x = -0.9f + 0.1f * (float)(_count % 10);
	const Vertex line[] = { { { x, 0.5f }, { 1, 1, 1 } }, { { x + 0.3f, 0.3f }, { 1, 0.5f, 0 } } };
	imgui_app::scene::draw(context, context.stream(std::span<const Vertex>(line)), imgui_app::scene::Primitive::Lines);
}
```

- Ce qui sert à chaque image se prépare une fois : programme, pipeline, tampons.
- `context.stream` convient à ce qui est refait à chaque image : rien à garder ni à libérer.
- La structure des `uniforms` suit les règles `std140` : une taille multiple de 16 octets.

Exemple complet : [`main.cpp`](../example/main.cpp) ; textures et profondeur : [`scene_test.cpp`](../example/scene_test.cpp).

## Une seconde fenêtre

Un écran pour l’orateur, ou une vue sur un autre moniteur. Elle partage les polices et les textures de la première.

```cpp
void frame() override
{
	if (ImGui::Button("Notes"))
		_second.open(_window, "Notes");						// a number after the title: that monitor, maximized
	if (_second.close_requested())
		_second.close();
	if (_second.is_open())
		_second.frame([this] { ImGui::Begin("Notes"); ImGui::TextUnformatted(_notes.c_str()); ImGui::End(); });
}
```

## Travailler en arrière-plan

`background()` découpe un long travail en petits morceaux entre deux images, sans fil d’exécution supplémentaire. La fenêtre reste fluide.

```cpp
bool background() override
{
	if (_queue.empty())
		return false;										// nothing left: the loop waits for the next frame
	index(_queue.back());									// a short piece of work
	_queue.pop_back();
	return true;
}
```

## Tester l’interface par script

Un fichier texte joue la souris, le clavier et les captures, une action par image. Toutes les captures de ce guide viennent de là.

```text
wait 2
click 160 170
wait 60
click 330 300
wait 90
shot feedback.png
quit
```

```sh
imgui_app_feedback --script example/feedback.txt
```

Une commande inconnue de la bibliothèque va à `Application::command`. De quoi mettre l’application dans l’état voulu sans passer par ses menus :

```cpp
bool command(const std::vector<std::string>& args) override
{
	if (args[0] != "open" || args.size() < 2)
		return false;
	on_drop({ args[1] });
	return true;
}
```

- `wait 3` laisse à l’interface le temps de réagir avant une capture.
- Les positions sont en pixels de la fenêtre ; `--width` et `--height` fixent sa taille, donc celle des captures.
- `log` écrit dans la sortie du programme, et `quit` le ferme.

Toutes les commandes : [référence](api.fr.md#script-de-test).
