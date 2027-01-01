# Actas: Rust frente a Blood

Medido el 2027-01-01 en maincreep (Ryzen 5 9600X, RTX 4070 SUPER, 14 GB de RAM) con Blood 0.0.29 y Rust 1.99.
Solo cubre la aplicación de escritorio. La herramienta de Python no se ha reescrito.
Las cifras son anteriores al medidor de audio fluido y al arreglo de la bandeja, que añaden unas cien líneas.

La meta era gastar la mitad que Rust, o menos, en todo salvo en tokens.

| Área | ¿Llega al 50 %? | Ahorro |
| --- | --- | --- |
| Compilación | Sí, en todas las medidas | 51–99 % |
| Tamaño instalado | Sí | 84 % |
| Ventana, panel, servicio y órdenes: tiempo y memoria | Sí, en todas las medidas | 61–100 % |
| CPU de la interfaz al usarla | Casi: 77 % al cambiar de reunión, 49 % al mover el puntero y 38 % en reposo | 38–77 % |
| Memoria después de transcribir | Sí, se devuelve toda la VRAM | 99,7 % o más |
| Transcribir | **No** | 26 % con CUDA, 19 % con CPU |
| Memoria mientras transcribe | **No** | 1–11 % |
| Tokens de código | **No**, Blood necesita más | 52 % más |

«Blood inicial» es la primera versión del port, antes de optimizar. Cada cifra es una mediana.

## Compilación

Seis hilos, sin red, con los paquetes ya descargados. Los cambios son reales y se comprueba que el ejecutable cambia.

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| Entrega · desde cero | 178,25 s | 13,44 s | 16,06 s | 91,0 % |
| Entrega · cambio de color | 4,091 s | 1,322 s | 0,761 s | 81,4 % |
| Entrega · cambio en el núcleo | 12,127 s | 3,800 s | 2,249 s | 81,5 % |
| Desarrollo · desde cero | 253,17 s | 6,71 s | 8,88 s | 96,5 % |
| Desarrollo · cambio de color | 1,010 s | 0,910 s | 0,450 s | 55,5 % |
| Desarrollo · cambio en el núcleo | 1,365 s | 2,539 s | 0,494 s | 63,8 % |
| Comprobación · desde cero | 112,00 s | 1,99 s | 2,00 s | 98,2 % |
| Comprobación · cambio de color | 0,300 s | 0,086 s | 0,035 s | 88,3 % |
| Comprobación · cambio en el núcleo | 0,502 s | 0,141 s | 0,112 s | 77,8 % |

Coste de la compilación desde cero. «PSS conjunto» es el pico de memoria de todos los procesos a la vez.

| Medida | Rust | Blood | Ahorro frente a Rust |
| --- | ---: | ---: | ---: |
| Entrega · CPU | 1 059,8 s | 66,2 s | 93,7 % |
| Entrega · PSS conjunto | 3 469 MiB | 685 MiB | 80,3 % |
| Entrega · RSS del mayor proceso | 1 396 MiB | 687 MiB | 50,8 % |
| Desarrollo · CPU | 1 494,5 s | 30,5 s | 98,0 % |
| Desarrollo · PSS conjunto | 4 059 MiB | 684 MiB | 83,2 % |
| Desarrollo · RSS del mayor proceso | 2 005 MiB | 686 MiB | 65,8 % |
| Comprobación · CPU | 631,5 s | 6,2 s | 99,0 % |
| Comprobación · PSS conjunto | 1 905 MiB | 384 MiB | 79,8 % |
| Comprobación · RSS del mayor proceso | 911 MiB | 394 MiB | 56,7 % |
| Entrega · ficheros de compilación | 2 606,6 MB | 235,6 MB | 91,0 % |
| Desarrollo · ficheros de compilación | 5 840,9 MB | 259,6 MB | 95,6 % |
| Comprobación · ficheros de compilación | 2 141,0 MB | 49,6 MB | 97,7 % |

El perfil de desarrollo de Rust compila sus dependencias con `opt-level = 2`. Por eso tarda más que el de entrega.

## Tamaño

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| Ejecutables | 87,28 MB | 4,84 MB | 4,45 MB | 94,9 % |
| Con wgpu-native en Blood | 87,28 MB | 14,17 MB | 13,78 MB | 84,2 % |
| Con la biblioteca, todo sin símbolos | 64,09 MB | 12,52 MB | 12,13 MB | 81,1 % |

Blood usa SQLite, Cairo y Pixman del sistema. Rust lleva SQLite y su biblioteca gráfica dentro del ejecutable.

## Interfaz en Wayland

Hyprland aislado, 1400×900. La memoria es PSS.

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| Abrir la ventana | 242,76 ms | 182,96 ms | 47,82 ms | 80,3 % |
| Panel con la ventana abierta | 36,07 ms | 97,10 ms | 8,81 ms | 75,6 % |
| Primer panel en segundo plano | 180,65 ms | 166,57 ms | 28,00 ms | 84,5 % |
| Reabrir el panel | 40,64 ms | 119,58 ms | 15,92 ms | 60,8 % |
| Segunda reapertura | 39,15 ms | 117,05 ms | 15,33 ms | 60,8 % |
| Interfaz en segundo plano | 24,1 MiB | 3,2 MiB | 2,8 MiB | 88,2 % |
| Ventana | 118,4 MiB | 83,7 MiB | 22,8 MiB | 80,8 % |
| Ventana y panel | 121,3 MiB | 107,0 MiB | 24,8 MiB | 79,5 % |
| Ventana y panel en la GPU NVIDIA | 92,0 MiB | 420,0 MiB | 0,0 MiB | 100,0 % |

CPU consumida por la ventana:

| Medida | Rust | Blood | Ahorro frente a Rust |
| --- | ---: | ---: | ---: |
| 6 s en reposo | 22 ms | 13 ms | 38,5 % |
| 240 movimientos del puntero | 164 ms | 83 ms | 49,3 % |
| 10 cambios de reunión | 215 ms | 50 ms | 76,7 % |

## Servicio y órdenes

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| Servicio disponible | 14,51 ms | 12,23 ms | 3,63 ms | 75,0 % |
| Servicio en reposo, PSS | 16,49 MiB | 7,35 MiB | 3,76 MiB | 77,2 % |
| `actas list` | 1,971 ms | 1,828 ms | 0,605 ms | 69,3 % |
| `actas status --json` | 1,627 ms | 1,542 ms | 0,334 ms | 79,5 % |
| `actas --help` | 1,608 ms | 1,509 ms | 0,310 ms | 80,7 % |
| `actas export m1 srt` | 1,983 ms | 1,853 ms | 0,632 ms | 68,1 % |
| `list` · CPU | 1,930 ms | 0,575 ms | 70,2 % |
| `list` · pico RSS | 14,57 MiB | 4,27 MiB | 70,7 % |
| `status` · CPU | 1,584 ms | 0,303 ms | 80,9 % |
| `status` · pico RSS | 12,75 MiB | 2,87 MiB | 77,5 % |
| `--help` · CPU | 1,573 ms | 0,280 ms | 82,2 % |
| `--help` · pico RSS | 12,34 MiB | 2,83 MiB | 77,1 % |
| `export` · CPU | 1,943 ms | 0,601 ms | 69,1 % |
| `export` · pico RSS | 14,67 MiB | 4,29 MiB | 70,8 % |

## Transcripción

Dos pistas sintéticas de 248 s. El tiempo incluye cargar los modelos.

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| CUDA · tiempo real | 2,58 s | 2,56 s | 1,91 s | 26,0 % |
| CUDA · CPU acumulada | 3,69 s | 3,80 s | 3,14 s | 14,9 % |
| CUDA · pico RSS | 1 576 MiB | 1 608 MiB | 1 409 MiB | 10,6 % |
| CPU · tiempo real | 11,24 s | 11,18 s | 9,16 s | 18,5 % |
| CPU · CPU acumulada | 40,93 s | 40,78 s | 38,37 s | 6,3 % |
| CPU · pico RSS | 3 545 MiB | 3 539 MiB | 3 432 MiB | 3,2 % |

Memoria del servicio y de su proceso de cálculo:

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| CUDA · PSS con modelos | 1 488 MiB | 1 448 MiB | 1 321 MiB | 11,2 % |
| CUDA · PSS tras descarga | 1 483,74 MiB | 1 443,57 MiB | 3,95 MiB | 99,7 % |
| CUDA · VRAM con modelos | 4 268 MiB | 4 268 MiB | 4 214 MiB | 1,3 % |
| CUDA · VRAM tras descarga | 234,00 MiB | 234,00 MiB | 0,00 MiB | 100,0 % |
| CPU · PSS con modelos | 3 591 MiB | 3 557 MiB | 3 437 MiB | 4,3 % |
| CPU · PSS tras descarga | 1 752,04 MiB | 3 153,02 MiB | 3,98 MiB | 99,8 % |

Casi todo el tiempo se va dentro de ONNX Runtime, que es el mismo en ambas versiones, con los mismos modelos y la misma
precisión. Blood gana en la carga simultánea de los modelos, el reparto de hilos y el trabajo repetido que se eliminó.
Bajar a la mitad exigiría otros modelos o menos precisión, y el resultado dejaría de ser comparable.

Los 73 segmentos coinciden en texto, tiempos y hablantes. La similitud de las huellas de voz es de 0,99999 o más.

## Código

| Medida | Rust | Blood inicial | Blood final | Ahorro frente a Rust |
| --- | ---: | ---: | ---: | ---: |
| Tokens de aplicación | 62 720 | 87 458 | 95 521 | ↑ 52,3 % |
| Líneas no vacías | 6 579 | 5 826 | 6 425 | 2,3 % |
| Tokens con pruebas y ejemplos | 69 214 | 96 079 | 104 220 | ↑ 50,6 % |

La cuenta usa `tiktoken` (o200k) e incluye el C propio. El aumento frente al port inicial viene sobre todo del dibujo
directo en Wayland (10 784 tokens de C frente a 4 518), que es lo que quita la GPU de la interfaz.

## Transparencia y colores

La opacidad medida sobre fondo negro y blanco es la misma en ambas versiones: 96,9 % en la ventana y 82 % en el panel.
Los colores del fondo difieren como mucho en un nivel de 255. El cambio de paleta de Noctalia o Hyprland y el modo
sólido se aplican con la ventana abierta. Se probó al 100 %, 125 % y 150 %.

| Rust | Blood |
| --- | --- |
| ![Actas en Rust](rust-wayland.png) | ![Actas en Blood](blood-wayland.png) |

## Qué se comprobó

- 31 pruebas de Rust y 47 de Blood, todas correctas.
- Grabación de dos pistas desde salidas virtuales, con pausa y marca.
- Una reunión de 33 minutos con 41 voces guardadas y otra en cola.
- Interrupción del motor y del servicio a mitad de una transcripción: se recupera la tarea y el audio queda intacto.
- En X11, la ventana abre con y sin transparencia disponible.

Sin comprobar en Blood: grabar la pantalla por el portal, descargar los modelos y el uso diario con llamadas reales.

## Repetir las medidas

Los [datos de cada ejecución](blood-metrics.json) incluyen los hashes de los binarios y del audio.
Las medidas de ventanas usaron guiones temporales que no están en el repositorio.

```sh
# Desde la raíz. Trabaja en una copia desechable.
python blood/tools/measure-build.py rust release --memory
python blood/tools/measure-build.py blood release --memory

# Audio sintético (necesita espeak-ng) y comparación en directorios aislados.
python blood/tools/fixture.py /ruta/audio
python blood/tools/measure-runtime.py /ruta/audio /ruta/modelos /ruta/rust /ruta/blood --runs 3
```

Cada directorio de programas contiene `actas`, `actasd` y `transcribe`. En Blood, también `.actas-ui/actas`.
`transcribe` se compila con `blood build daemon.transcribe.main` en Blood y con el ejemplo `transcribe` de `actas-engine` en Rust.
