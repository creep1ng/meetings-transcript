#!/usr/bin/env python3
"""Synthesize two 248 s tracks locally. Usage: fixture.py EMPTY_DIRECTORY."""

import ctypes as c
import hashlib
import os
from pathlib import Path
import subprocess
import sys

root = Path(sys.argv[1])
root.mkdir(parents=True, exist_ok=True)
prefix = os.environ.get("ESPEAK_ROOT")
lib = c.CDLL(str(Path(prefix) / "lib/x86_64-linux-gnu/libespeak-ng.so") if prefix else "libespeak-ng.so")
rate = lib.espeak_Initialize(2, 0, os.fsencode(Path(prefix) / "share") if prefix else None, 0)
assert rate > 0
lib.espeak_ng_SetRandSeed(1)
samples = bytearray()


@c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_int, c.c_void_p)
def callback(p, n, events):
    if p:
        samples.extend(c.string_at(p, 2 * n))
    return 0


lib.espeak_SetSynthCallback(callback)


def say(text, voice):
    samples.clear()
    if lib.espeak_SetVoiceByName(voice.encode()):
        raise RuntimeError(voice)
    data = text.encode() + b"\0"
    if lib.espeak_Synth(data, len(data), 0, 1, 0, 1, None, None):
        raise RuntimeError("espeak_Synth failed")
    return bytes(samples)


texts = [
    "Buenos días a todos. Hoy vamos a revisar los acuerdos de la reunión anterior y a repartir las tareas de esta semana. Quiero empezar con las dos preguntas que nos quedaron pendientes el martes por la tarde.",
    "Hola, buenos días. Ayer terminamos el primer informe de resultados. Nos falta comprobar los tiempos que aparecen en el documento compartido antes de publicar los datos. ¿Podemos enviar una copia a María para que lo revise?",
    "Sí, yo me encargo. En la oficina me dijeron que estará disponible a partir del jueves y que tiene una propuesta nueva para nosotros. La semana que viene podemos reservar una hora y revisar los cambios con el equipo completo.",
    "Por mi parte sigue pendiente la revisión de las pruebas de audio. En el ordenador de la sala se oye bastante bien, aunque los asistentes que están en casa dicen que de vez en cuando se pierde alguna palabra.",
    "Vamos a cambiar el cable y a probar con el otro micrófono. Es importante saber si las dos personas se escuchan al mismo tiempo. Así podremos comparar el resultado de las grabaciones sin hacer cambios en la configuración.",
    "Me gustaría añadir una cosa a la lista. Tenemos un problema con el calendario porque los avisos aparecen dos veces en el teléfono. ¿Hay alguna manera de quitar las reuniones repetidas sin perder las notas que hemos escrito?",
    "Creo que tenemos una copia de seguridad del viernes. Antes de tocar nada vamos a consultar la fecha del último cambio. En unos minutos te paso por correo los detalles y el enlace a la carpeta.",
    "Perfecto. También tengo una pregunta sobre los gastos del viaje. Me han pedido los tiquetes para el tren y las facturas del hotel. ¿A quién se los envío? Si te parece bien me acerco a la oficina después del almuerzo.",
    "Envíalos al departamento de contabilidad antes de las cuatro, por favor. Yo les voy a avisar para que te indiquen los pasos que hay que seguir. No olvides incluir el número de la reserva en el mensaje.",
]
length = 248
tracks = [bytearray(2 * rate * length) for _ in range(2)]
at = rate // 2
i = 0
while at < rate * length:
    who = i % 3
    voice = ["es+m3", "es+f3", "es-419+m2"][who]
    clip = say(texts[i % len(texts)] + f" Punto número {i+1}.", voice)
    assert len(clip) > rate
    end = min(rate * length, at + len(clip) // 2)
    tracks[int(who != 0)][at * 2 : end * 2] = clip[: (end - at) * 2]
    at = end + rate * (350 + 100 * (i % 4)) // 1000
    i += 1
for name, buf in zip(("mic", "system"), tracks):
    p = root / f"{name}.wav"
    subprocess.run(
        [
            "ffmpeg",
            "-loglevel",
            "error",
            "-n",
            "-f",
            "s16le",
            "-ar",
            str(rate),
            "-ac",
            "1",
            "-i",
            "-",
            "-ar",
            "16000",
            "-bitexact",
            str(p),
        ],
        input=buf,
        check=True,
    )
    print(name, len(buf), hashlib.sha256(p.read_bytes()).hexdigest())
