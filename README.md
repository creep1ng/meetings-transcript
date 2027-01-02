# Actas

Graba y transcribe tus reuniones (Meet, Teams, Zoom…) en tu propio equipo, en Linux con PipeWire y Wayland.
Graba tu micrófono y el audio del sistema por separado, transcribe con Parakeet TDT 0.6B v3, separa los
hablantes con Sortformer y reconoce las voces guardadas entre reuniones.

| Programa | Qué hace |
| --- | --- |
| `actasd` | Servicio: detecta llamadas, graba, transcribe en cola, y pone el icono de la bandeja y las notificaciones. |
| `actas` | Ventana con la biblioteca, panel de grabación (`actas popover`) y línea de órdenes. |
| [`noctalia-plugin/`](blood/noctalia-plugin) | Widget de barra para Noctalia 5. |

El código está en [`blood/`](blood/README.md), con las instrucciones de compilación. Las decisiones de
diseño están en [`docs/gui-decisions.md`](docs/gui-decisions.md).

## Instalación

Instala antes los [requisitos](blood/README.md#compilar-sin-instalar).

```sh
blood/install.sh             # compila, instala en ~/.local/bin y arranca el servicio
actas models download        # unos 3 GB
```

Después, en Noctalia: Ajustes → Barra → añadir el widget «Actas». En Hyprland, añade `require("actas")` a
`~/.config/hypr/hyprland.lua` (reglas del panel de grabación).

## Uso

- **Detección**: cuando un navegador (o Zoom, Teams, Discord…) abre el micrófono durante 5 s, Actas te sugiere
  grabar. El título de la ventana da nombre a la grabación. «Siempre con este título» crea una regla para
  grabar sin preguntar.
- **Barra**: clic → panel de grabación; clic derecho → grabar o detener. En la bandeja, clic central → grabar o detener.
- **Pistas**: tu micrófono es «Yo» y el audio del sistema, los demás. El eco que tu micrófono capta de los
  altavoces se silencia antes de transcribir.
- **Voces**: «Guardar voz» asocia la huella de un hablante a un nombre, y se reconoce sola en las siguientes
  reuniones (umbral en Ajustes).
- **Exportar**: guarda la transcripción en Markdown, TXT, SRT y JSON junto a la grabación. También
  `actas export ID [md|txt|srt|json]`.
- **Exportar a Notion**: eliges una página o una base de datos y Actas hace el resto en segundo plano, aunque
  cierres la ventana. Codex limpia la transcripción con un modelo barato: corrige la puntuación y quita muletillas
  y repeticiones, **sin resumir**. Necesita Codex con la sesión iniciada y Notion conectado en sus apps. El modelo y
  las instrucciones se cambian en Ajustes. También `actas notion find [TEXTO]` y `actas notion send ID ENLACE`.
  **Es lo único que envía la transcripción fuera del equipo** (a OpenAI y a Notion); el audio nunca sale.

`actas help` muestra todas las órdenes.

## Ficheros

| Ruta | Contenido |
| --- | --- |
| `~/.config/actas/config.toml` | Configuración (la escribe la ventana de Ajustes). |
| `~/.local/share/actas/actas.db` | Biblioteca: reuniones, transcripciones y voces. |
| `~/.local/share/actas/recordings/<id>/` | `recording.mkv` (dos pistas Opus), `mic.wav`, `system.wav`, `transcript.md` y, si exportas, `exports/`, o `transcript-clean.json` y `notion.json`. |
| `~/.local/share/actas/models/` | Modelos ONNX. |

## Licencia

MIT
