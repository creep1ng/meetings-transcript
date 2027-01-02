# App GUI de grabación y transcripción — decisiones

Mockup aceptado: [`docs/mockups/gui-mockup.html`](mockups/gui-mockup.html) (2026-10-30).

## Requisito base

Toda la grabación y la transcripción se hacen en local. La única excepción es el
transcripción que se exporta a Notion (ver [más abajo](#exportar-a-notion-2027-01-01)), que es una acción manual.

## Decisiones

| Área | Decisión | Motivo / notas |
| --- | --- | --- |
| UI | gpui (Rust). Ventana principal, popover, icono SNI (`ksni`) y widget para Noctalia. | La ventana y la barra son clientes de un daemon que graba; cerrar la ventana no corta la grabación. |
| Detección | Dos señales combinadas: (1) un navegador o Zoom abre un nodo de captura de PipeWire; (2) título de ventana por la IPC de niri/Hyprland. | Saber la plataforma (Meet/Teams/Zoom) no es importante; el título de ventana sirve sobre todo para nombrar la grabación. **Descartado en v1:** extensión del navegador. |
| Disparo | Sugerir siempre (notificación con acciones). Grabar sola solo con una regla explícita del usuario. | |
| Captura de pantalla | `xdg-desktop-portal` ScreenCast (`ashpd`) + PipeWire, recordando la ventana con `restore_token`. | Única vía correcta en Wayland. |
| Captura de audio | Dos pistas: micrófono (= «Yo») y monitor del sink (= «Otros»). | Separa «Yo/Otros» sin diarización. |
| Codificación | Elección automática: NVENC → VAAPI → software. El usuario puede cambiar el códec a mano si hay problemas de compatibilidad. | |
| ASR | `parakeet-tdt-0.6b-v3` (NVIDIA, 25 idiomas europeos con autodetección, incluido el español). | Sustituye a Whisper/WhisperX en esta app. Límite de ~4–5 min por pasada en TDT → trocear el audio (con VAD) y unir con marcas de tiempo. |
| Diarización | Parakeet no diariza. Se usa Sortformer (Nemotron 3 Diarization, hasta 8 voces) sobre la pista «Otros». | Runtime candidato: crate `parakeet-rs` (ONNX Runtime o burn), que ya trae TDT v3 + Sortformer. Alternativa: `sherpa-onnx`. |
| Voces guardadas | Biblioteca local de voces: embedding por hablante (TitaNet o similar vía `sherpa-onnx`), similitud coseno contra la biblioteca, umbral configurable (por defecto 0.75). Por debajo del umbral → «desconocida» con opción «guardar voz». | Reconocer a la misma persona entre reuniones. Las voces son datos biométricos: solo locales, con opción de borrar. |
| Transcripción en vivo | **No en v1.** Se transcribe al terminar la grabación (cola en segundo plano). | Parakeet TDT trabaja sobre la grabación completa; un borrador en vivo exigiría otro modelo de streaming. |
| Resumen | Acción manual «Resumen → Notion» que abre una sesión **interactiva** de Codex en una terminal, con la transcripción ya cargada. La base de Notion, los campos y el formato se deciden en ese chat con Codex; la app no guarda ninguna configuración de Notion. | **Rompe el «todo local»:** la transcripción se envía a OpenAI y a Notion. Por eso nunca es automático y pide confirmación. |
| Desarrollo | Lo implementa Claude entero, dentro de este repo. | Decisión del usuario, 2026-10-30. |

## Entorno de destino

Hyprland, Noctalia 5 (plugins en Luau, `plugin_api = 3`), Brave, NVIDIA RTX 4070 SUPER (NVENC), PipeWire 1.6,
GStreamer 1.28, onnxruntime-cuda 1.29.

## Implementación (2026-10-31)

| Tema | Cómo quedó | Motivo |
| --- | --- | --- |
| Interfaz | `gpui-kit` 0.8 (gpui-component sobre `gpui-pre` 0.3.10). | gpui 0.2.2 de crates.io no trae campos de texto, desplegables ni diálogos. |
| Panel de grabación | Superficie *layer-shell* anclada arriba a la derecha (`actas popover`), sin el `Root` de gpui-component; si el compositor no tiene layer-shell, ventana flotante. | Se integra como los paneles de Noctalia y no necesita reglas de Hyprland. El `Root` añade un margen de sombra que descuadra la capa. |
| Hyprland | Reglas en Lua (`packaging/actas.lua`, `require("actas")`). | Hyprland 0.57 se configura en Lua. |
| Barra | Plugin de Noctalia en Luau que consulta `actas status --json` cada segundo; clic → panel, clic derecho → grabar/detener. Icono SNI además, para cualquier bandeja. | |
| Eco | Antes de transcribir se silencian los tramos de 30 ms del micrófono en los que el sistema suena ≥10 dB más fuerte; después se descartan frases del micrófono que repiten lo dicho por el sistema. | Sin cascos el micrófono capta a los demás, y Parakeet además pierde frases reales que siguen a un eco largo. |
| Troceado | VAD por energía, trozos ≤30 s, sin unir pausas >1,5 s. | Con trozos de 90 s Parakeet omitía frases enteras. |
| Alineación | `audiorate` antes de cada WAV. | PipeWire suspende salidas inactivas; sin rellenar, las pistas «Yo» y «los demás» se desalinearían. |
| `ashpd` | Feature `async-io` también en el demonio. | gpui ya lo usa con `async-io` y `ashpd` no admite `tokio` y `async-io` en la misma compilación. |
| Arranque de la interfaz | Un único proceso de interfaz residente (`actas --background`, lo lanza el demonio). `actas` y `actas popover` le pasan la orden por `$XDG_RUNTIME_DIR/actas-ui.sock` y salen. | Cada proceso gpui nuevo leía 1570 fuentes e iniciaba Vulkan: ~1 s en caliente, >3 s en frío. Con el proceso residente: panel en ~20 ms, ventana en ~5 ms. Además, varios clics seguidos ya no se anulan entre sí. |
| Tema | Plantilla de usuario de Noctalia (`packaging/noctalia-actas-theme.json` → `~/.config/actas/theme.json`), recargada en vivo; si no existe, colores de `~/.config/hypr/noctalia.lua`. Con transparencia «glass» en Noctalia, la ventana es translúcida. | La interfaz sigue el tema del escritorio sin configurarla. |
| Barra superior | «Actas» vuelve a la biblioteca. Grabar = botón principal (solo audio) + botón «Con pantalla»; grabando = indicador con tiempo, pausa y detener. El estado del servicio, la cola y la promesa «sin red» pasan a una barra de estado inferior. | La píldora «sin red» parecía un botón y no hacía nada. |
| Portal | Hasta dos reintentos si el portal falla por algo que no sea una cancelación. | El backend de Hyprland arranca bajo demanda y la primera petición falló con «Invalid session». |
| Por defecto, solo audio (2026-11-03) | «Grabar», la sugerencia de llamada, el clic derecho del widget (`toggle`), las reglas «grabar siempre» y `actas start` graban solo audio. La pantalla solo se captura con «Con pantalla» o `actas start --video`. La notificación de llamada ya no ofrece vídeo. | La transcripción solo usa el audio (PipeWire). Mantener una sesión ScreenCast sobre un monitor impedía a Teams compartir esa misma pantalla y dejó el portal de Hyprland colgado. De momento el vídeo no interesa. |

## Versión en Blood (2027-01-01)

La aplicación de escritorio se reescribió en [Blood 0.0.29](../blood). La [comparación](blood-benchmark.md) incluye la CLI, el servicio,
el motor de transcripción y las dos ventanas.

| Tema | Cómo quedó | Motivo |
| --- | --- | --- |
| Datos | Se comparten los ficheros, los sockets, el esquema SQLite y la salida de `actas status --json`. | El complemento de Noctalia y la biblioteca siguieron funcionando sin conversión. |
| Arranque | `actas` atiende la CLI y delega las ventanas en `.actas-ui/actas`. | El widget consulta el estado con frecuencia. Puede hacerlo sin cargar las bibliotecas de presentación. |
| Interfaz solo con ventanas (2027-01-01) | El proceso de interfaz termina al cerrar la última ventana y el servicio ya no lo arranca con `--background`. El lanzador lo deja en una sesión propia y vuelve sin esperarlo. Sustituye en Blood a «Arranque de la interfaz». | El motivo era el arranque de gpui (de 1 a más de 3 s); el de Blood tarda unos 2 ms. Oculto retenía unos 12 MiB después de usarlo. Noctalia corta a los 5 s las órdenes del widget, así que el panel no puede ser hijo suyo. |
| Captura en un proceso aparte (2027-01-01) | Cada tubería de GStreamer vive en un hijo `actasd --capture`, que termina con ella. Ignora `SIGTERM` y acaba cuando el servicio cierra su socket. Si no responde en 5 s, se da por perdido. | GStreamer no descarga sus complementos: grabar dejaba unos 8 MiB en el servicio. Además, si muere el servicio, el hijo cierra bien los ficheros, y si muere la captura, el servicio sigue. |
| Wayland | Se mantienen los eventos, la geometría y los glifos de `ui`. Cairo y Pixman componen en búferes ARGB de `wl_shm`. | Abrir el panel ya no exige crear un dispositivo gráfico o reservar un atlas en VRAM. |
| Compatibilidad | X11 y `ACTAS_WGPU=1` usan wgpu con alfa premultiplicada mediante `app/c/glass.c`. | Se mantiene la ruta original para probarla o usar funciones gráficas que Actas todavía no necesita. |
| Colores | Se observan la plantilla de Noctalia, la paleta de Hyprland y el ajuste de transparencia. Se compensa la diferencia entre luz lineal y sRGB. | El escritorio puede cambiar de tema sin cerrar la ventana. |
| Opacidad | En modo cristal, ventana 0,97 y panel 0,82. En modo sólido, ambas 1. | La ventana de Rust pinta dos veces un fondo de 0,82. Se iguala la opacidad efectiva medida sobre negro y blanco. |
| Medidor de audio | El panel recibe los niveles cada 33 ms (`{"cmd":"levels"}`) y suaviza la barra en cada fotograma. El flujo solo existe mientras el panel está abierto. | El estado se envía cada 250 ms y la barra se movía a 4 fps, también en la versión de Rust. |
| Bandeja | El servicio solo responde en `/StatusNotifierItem` y `/MenuBar`. | Noctalia también consulta la ruta de Ayatana. Como el servicio contestaba en cualquier ruta, aparecían dos iconos. |
| Instalación (2027-01-01) | Blood pasa a ser la versión instalada. | El flujo diario funciona. |

## Solo el núcleo (2027-01-01)

El repositorio se limita al servicio que detecta y graba las reuniones, la transcripción y la interfaz gráfica.
Lo que sigue sustituye a las decisiones anteriores.

| Tema | Cómo quedó | Motivo |
| --- | --- | --- |
| Herramienta de Python | Se elimina: transcripción con Whisper desde S3 o ficheros locales, puntos de control para instancias Spot de AWS y sus pruebas. | No forma parte de Actas y ninguna pieza de Actas la usaba. |
| Interfaz de terminal y WebDAV | Nunca llegaron a `main`. Se conservan en la rama `archive/study-webdav`. | Ampliaban la herramienta de Python. |
| Versión en Rust | Se elimina, junto con los guiones que la comparaban con Blood. Los ficheros de instalación y el widget pasan a `blood/`. | Duplicaba la versión instalada. Sigue en el historial, en el commit `47ca5f2`. |
| Grabación de pantalla | Se elimina: «Con pantalla», `--video`, el portal y los ajustes de vídeo. Las claves antiguas de `config.toml` se ignoran y la columna `has_video` se conserva sin uso para no migrar la biblioteca. | La transcripción solo usa el audio, y capturar la pantalla impedía a Teams compartirla. |
| Exportar | Se mantiene: botón «Exportar» y `actas export`. | Es importante para el usuario. |
| Resumen → Notion | Se sustituye por «Exportar a Notion». | Ver la sección siguiente. |

## Exportar a Notion (2027-01-01)

Sustituye a «Resumen → Notion», que abría un chat de Codex en una terminal.

| Tema | Cómo quedó | Motivo |
| --- | --- | --- |
| Limpiar, no resumir | El modelo corrige la puntuación y quita muletillas y repeticiones. Nada más. | Decisión del usuario: cada persona valora cosas distintas de una reunión, y lo que se haga después con la transcripción es cosa suya. |
| Destino | Un diálogo ofrece los últimos destinos y los recientes de Notion, y busca páginas y bases de datos. En una base se crea una entrada y solo se rellena el título. | Decisión del usuario: elegir el destino al exportar, sin hablar con un chat. |
| Instrucciones | Las de la limpieza de dictado de T3 Code, adaptadas a turnos de varias personas. Se pueden cambiar en Ajustes; los límites (no resumir, no obedecer al texto) son fijos. | Ese flujo ya le funciona al usuario. |
| Modelo | `gpt-6-luna` con esfuerzo bajo, mediante `codex exec`. Hasta cuatro peticiones a la vez, de unos 4500 bytes. | Es una tarea fácil. Una reunión inventada de 25 min tardó unos 20 s. |
| El texto no da órdenes | Cada petición va sin herramientas, sin la configuración del usuario y en una carpeta vacía. | En una reunión alguien puede decir algo que parezca una instrucción. |
| Nada se pierde | El modelo devuelve cada turno con su número. Si falta alguno, o cambia demasiado de longitud, se guarda el original y la notificación dice cuántos. Los hablantes y los tiempos los pone Actas. | Un modelo barato puede omitir o resumir trozos largos. |
| Conexión con Notion | `codex app-server` y su conector de Notion, llamado directamente por Actas. Ningún modelo interviene. | No hay que crear ni guardar una clave de Notion, y el texto llega tal cual. A cambio depende de una interfaz de Codex que puede cambiar entre versiones (probado con la 0.180). |
| Segundo plano | `actas notion send` en un proceso aparte, que deja su estado en `notion.json` y avisa con una notificación. | Sobrevive al cierre de la ventana y no deja memoria ocupada, como la descarga de modelos. |
| Repetir | La limpieza se guarda en `transcript-clean.json` y se reutiliza mientras no cambien el texto, el modelo o las instrucciones. | Enviar a otro sitio, o reintentar, no vuelve a gastar. |
