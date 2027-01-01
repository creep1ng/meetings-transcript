# Actas en Blood

Esta versión de [Actas](../desktop) usa [Blood](https://github.com/anomalyco/blood) 0.0.29.
Comparte con Rust la configuración, la biblioteca SQLite, los modelos, los sockets, el complemento
de Noctalia y la plantilla de colores. Se puede cambiar de versión sin convertir los datos.
Consulta la [comparación de rendimiento](../docs/blood-benchmark.md) y las
[decisiones de interfaz](../docs/gui-decisions.md).

## Compilar sin instalar

Se necesitan GNU Make, Blood 0.0.29, Clang con C23 y las cabeceras y bibliotecas de SQLite,
GStreamer (incluido `gstfft`), ONNX Runtime, Cairo, Pixman, Wayland, HarfBuzz, FreeType, Fontconfig,
xkbcommon y XCB. Para la ruta gráfica alternativa hace falta
[wgpu-native](https://github.com/gfx-rs/wgpu-native/releases) v29 con `include/webgpu/`
y `lib/libwgpu_native.so` en `$WGPU`. La grabación usa PipeWire con PulseAudio, y el vídeo
requiere el portal de escritorio. La descarga de modelos usa curl.

Desde este directorio, con los paquetes de `package.lock` disponibles en la caché local, ejecuta

```sh
export PATH="$HOME/.blood/toolchains/v0.0.29:$PATH"
export WGPU="$HOME/.local/wgpu-native"
make -j3 PROFILE=release
make check
BLOOD_NO_VERDICT_CACHE=1 make test
```

El proyecto fija Blood 0.0.29 y otras versiones lo rechazan, aunque pueden estar instaladas a la vez.
Make compila sin red. En un sistema nuevo, `blood pkg fetch` permite obtener antes los paquetes.
`make -j3` genera la versión de desarrollo en `target/dev`. La primera compilación usa seis
hilos para un ejecutable a la vez, empezando por la interfaz. Después, Make puede reconstruir
los tres en paralelo, cada uno con dos hilos y su propia caché. `make -j1 BLOOD_JOBS=2`
limita la concurrencia en equipos con poca memoria. Si cambias de SDK, añade `-B` a Make.

| Ejecutable en `target/release` | Función |
| --- | --- |
| `actas` | Procesa la línea de órdenes. Para mostrar una ventana, contacta con la interfaz abierta o inicia la de este directorio, sin esperar a que termine. |
| `.actas-ui/actas` | Mantiene las ventanas, el panel y la reproducción. Termina al cerrar la última ventana. Conserva esta ruta relativa al copiar la aplicación. |
| `actasd` | Detecta llamadas, graba, atiende la cola de transcripción y gestiona la bandeja y las notificaciones. |

El motor usa VAD, Parakeet, Sortformer y CAM++ sobre ONNX Runtime. Cuando hay trabajo, `actasd`
inicia otra instancia de sí mismo para calcular la transcripción. El servicio principal conserva
el control de SQLite. El proceso de cálculo atiende la cola y termina tras `unload_after_secs`
sin trabajo para que Linux libere también la memoria de CUDA. Si se cierra el servicio durante
una transcripción, la tarea vuelve a la cola al arrancar.

Cada captura usa también un proceso propio, `actasd --capture`, que termina al parar la grabación.

La aplicación y el servicio se conectan por defecto a la biblioteca y a los sockets del usuario.
Para probarlos con datos sintéticos y directorios aislados,
sigue el [procedimiento de medición](../docs/blood-benchmark.md#repetir-las-medidas).

## Instalación opcional

`./install.sh` sustituye la aplicación de Rust en `~/.local/bin`, instala la interfaz privada,
configura Noctalia y reinicia el servicio de usuario. Para volver a Rust ejecuta
`../desktop/install.sh`. Cierra antes cualquier grabación en curso.

## Transparencia y colores

- [El tema](app/theme.blood) lee `~/.config/actas/theme.json` y, en su ausencia,
  `~/.config/hypr/noctalia.lua`. También observa `transparency_mode` en
  `~/.local/state/noctalia/settings.toml`. Los cambios se aplican con las ventanas abiertas.
- En Wayland la interfaz conserva la composición de texto y la distribución de `ui`.
  [Cairo](app/c/actas-shm.h) dibuja las formas y los glifos de Actas en búferes ARGB compartidos
  con el compositor. Pixman acelera el texto opaco alineado con píxeles. Las ventanas se abren
  sin inicializar una GPU dedicada.
- X11 usa wgpu. Para probar esa ruta en Wayland inicia un proceso nuevo con `ACTAS_WGPU=1`.
  [glass.c](app/c/glass.c) pide alfa premultiplicada. El tema compensa la mezcla en luz lineal
  para conservar el aspecto de los colores sRGB. Si la pantalla no admite transparencia, la ventana
  se abre opaca.

## Diferencias de interfaz con Rust

- `ui` carece de barras de desplazamiento, globos de ayuda y entrada por IME en Wayland.
  La barra de estado explica los botones.
- Se usa la tipografía del sistema (`fc-match sans-serif`) y la ventana incluye un botón × propio.
- Los avisos de error se quedan hasta que se cierran.
- El campo «Terminal» de Ajustes admite argumentos entre comillas.
- Solo el usuario puede leer `transcript.md` (0600).
