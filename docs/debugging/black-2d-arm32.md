# Menús y sprites 2D negros: hallazgo del 1 de enero de 2027

**Una prueba temporal recuperó los fondos, textos y paneles del menú de selección de partida.**
Se cambió únicamente la operación RGB de una etapa TEV, de `AddSigned` a `Replace`,
en seis plantillas del juego en memoria. El usuario vio aparecer la imagen y se
guardó la captura que aparece abajo. No se cambió el código del renderizador ni se
compiló un APK para esta prueba. No es todavía una corrección permanente ni una
demostración de la causa original.

## Entorno confirmado

| Dato | Valor |
| --- | --- |
| Teléfono | Redmi 9A, Xiaomi M2006C3LG, dandelion |
| Sistema | Android 11 / API 30, userspace armeabi-v7a |
| GPU del juego | PowerVR Rogue GE8320, Vulkan 1.1.131, controlador 1.13@5776728 |
| Paquete | `com.mh4u.native`, actividad `com.mh4u.port.GameActivity` |
| App | 1.0.2 |
| APK inicial | `MH4U-32bit-port-d71c8ae-armeabi-v7a.apk` |
| APK de la prueba | `MH4U-32bit-port-632e984-armeabi-v7a.apk`, descargado de GitHub, instalado con `adb install -r` |
| Juego | `0004000000126300`, versión `usa_v130` según el runtime |
| Biblioteca del usuario | tools ID `56e7017a868192b1` |

El archivo de actualización del usuario se llama «Update v1.1», pero su cabecera
CIA declara versión 1072, **v1.3.0**. El runtime también identifica `usa_v130`. No
identificar una versión únicamente por el nombre del archivo.

El usuario informa que MH4U funciona en Pocket Native con Vulkan en este teléfono.
Los archivos preparados y el proceso de recompilación son distintos en los dos
proyectos: sirve como referencia, pero aún no es una comparación con entradas
idénticas. No se modificó Pocket Native.

## Qué mostraron las capturas y los logs

Antes de la prueba, los controles de Android eran visibles, pero faltaban fondos
y textos del juego. Paneles negros tapaban franjas del personaje 3D.

Las texturas 2D se decodificaban con color y alfa. Los vértices del camino CPU
llegaban con RGB `0.5, 0.5, 0.5` aun con atributos de entrada de color `255`.
Un dibujo registrado utilizaba estas etapas:

```text
0:1(0,3,14)a(0,3,14)x1
1:3(15,6,14)a(15,14,14)x2
```

Interpretación de RGB: etapa 0 = `PrimaryColor * Texture0`; etapa 1 =
`AddSigned(Previous, Texture3)`, multiplicador RGB 2. El comando real de fuentes
de la etapa 1 era `0x0EEF0E6F`, su operación `0x00000003`, y su escala
`0x00000001`. El código trata Texture3 como cero cuando la unidad procedural
está desactivada. En estos dibujos, la expresión aproximada es:

```text
previous = 0.5 * textura
salida RGB = clamp(2 * clamp(previous + 0 - 0.5, 0, 1), 0, 1)
```

Esto elimina el color de las muestras del sprite. El readback confirmó que un
dibujo CPU cambiaba 63.910 píxeles y dejaba RGB negro: no era simplemente un
dibujo ausente. El generador además redondea a precisión de byte entre etapas.

El procesador recibió `0x0EEF0E6F` desde la lista de comandos; no es solamente
una lectura equivocada del log ni un cambio introducido al construir la clave
del shader. El escaneo existente encontró ese valor tanto en listas como en
plantillas. **No se ha demostrado todavía por qué esas plantillas contienen
esa combinación.**

La prueba con `MH4N_PICA_NATIVE=off` mantuvo el fallo. Esto no demuestra que
todo el camino de vértices sea correcto; indica que desactivar los programas
PICA compilados no bastó para recuperar el 2D. Los intentos anteriores de
limitar LOD tampoco habían resuelto el fallo visible.

## Prueba que recuperó la imagen

Se usó el motor Gateway que la app ya incorpora, con un archivo separado:
[black-2d-texture-probe.txt](black-2d-texture-probe.txt). No se sobrescribió el
archivo habitual de cheats del usuario.

Por cada plantilla se comprueba que su palabra de fuentes siga siendo
`0x0EEF0E6F` y que su operación siga siendo `0x00000003`. Solo entonces se
escribe `0x00000000` en la operación, situada ocho bytes después:

| Fuentes, dirección virtual del juego | Operación, dirección virtual | Cambio |
| --- | --- | --- |
| `0x010E8D60` | `0x010E8D68` | `3 → 0` |
| `0x010E8DE4` | `0x010E8DEC` | `3 → 0` |
| `0x010E8E68` | `0x010E8E70` | `3 → 0` |
| `0x010E8F28` | `0x010E8F30` | `3 → 0` |
| `0x010E8FAC` | `0x010E8FB4` | `3 → 0` |
| `0x010E9030` | `0x010E9038` | `3 → 0` |

El cambio sustituye **AddSigned por Replace en RGB**. No cambia las fuentes,
el multiplicador RGB 2, la operación alfa Replace ni la escala alfa 1.
La salida pasa aproximadamente a `2 * (0.5 * textura)`, con el redondeo del
renderizador. No se han medido diferencias de color frente a una referencia.

Estas direcciones se observaron en `usa_v130`; no extenderlas a otras versiones
sin comprobarlas. Es una intervención de diagnóstico en memoria del juego, no
una propuesta de sustituir AddSigned globalmente en el renderizador.

El log de la ejecución visible confirmó:

```text
[Info] Cheats: 1 cheat(s) in /sdcard/Android/data/com.mh4u.native/files/texture-probe.txt, 1 on
[Info] Cheats: on: [TextureProbe]
```

El usuario confirmó «vi algo! SALE!!!!!!». La captura muestra fondos, textos,
paneles de selección y el personaje sin aquellas franjas negras:

![Selección de partida tras activar la prueba](images/black-2d-probe-20270101.png)

Todavía falta verificar otros menús, HUD, transparencias, efectos y juego dentro
de una misión. Esta captura no demuestra que todo el juego esté corregido.

## Repetir o retirar la prueba

Guardar primero el `launch.txt` actual y el log del móvil. La ruta base es
`/sdcard/Android/data/com.mh4u.native/files`. Conservar las entradas existentes
`game=`, `code=` y `user=`; no copiar rutas de otro teléfono.

1. Copiar el archivo de prueba de este directorio al móvil como
   `texture-probe.txt`, dentro de la ruta base.
2. Añadir a `launch.txt`, conservando otros argumentos necesarios:

   ```text
   env=MH4N_SPRITE_LOG=0 MH4N_STREAM_LOG=0 MH4N_TEX_LOG=0
   args=--cheats /sdcard/Android/data/com.mh4u.native/files/texture-probe.txt
   ```

3. Reiniciar la app mediante `adb shell am force-stop com.mh4u.native` y
   `adb shell am start -n com.mh4u.native/com.mh4u.port.GameActivity`. Evitar
   interrumpir una escritura de partida. La actividad de selección de carpeta
   puede reescribir `launch.txt`; comprobarlo si la prueba deja de activarse.
4. Confirmar `TextureProbe` activado en `log.txt` y obtener una captura
   estática con `adb exec-out screencap -p`.

Para retirar la prueba, quitar el argumento `--cheats` que apunta a este
archivo y reiniciar el proceso. Los cambios de memoria no sobreviven al
reinicio sin la prueba. No borrar datos, partidas ni cachés.

Al documentar este hallazgo, el teléfono quedó ejecutando **el APK 632e984 con
TextureProbe activo**, con los tres presupuestos de log anteriores en cero y
sin argumentos de volcados de memoria. No se restauró el APK anterior.

## Continuar la investigación

### Integración solicitada por el usuario

Después de validar la prueba, el usuario pidió incluir el cheat directamente y
conservar el renderizador. `mh4n/native/src/cheats/black_2d_cheat.h` contiene el
mismo programa Gateway; `cheats_step.cpp` lo ejecuta una vez por frame, separado
del archivo de cheats del jugador. Se activa automáticamente solo en Android
ARM32, título USA `0004000000126300` y biblioteca identificada como `usa_v130`.
Mantiene las dos condiciones por plantilla y escribe únicamente las seis
palabras de operación RGB. No requiere recompilar la biblioteca del juego.

Para desactivarlo en una prueba, usar `MH4N_BLACK_2D_CHEAT=0` en `env=` o
`--no-cheats` en `args=`. No modifica ni guarda el archivo de cheats del usuario.
La app registra `ARM32 black 2D compatibility cheat active` cuando lo activa.
Al validar el nuevo APK, retirar el argumento al archivo `texture-probe.txt`
para comprobar que la integración funciona por sí sola.

El workflow Android compila y ejecuta en GitHub la pequeña regresión
`scripts/tests/black_2d_cheat_test.cpp`: seis plantillas, condiciones que
coinciden o fallan, repetición sin nuevas escrituras y selección de título,
versión y arquitectura. La captura de arriba valida el programa Gateway
original; no equivale a una validación del APK que incorpora esta integración.

- Rastrear cómo se construye o carga la plantilla de 0x84 bytes y por qué su
  etapa 1 termina con esa combinación de fuentes, operación y escala.
- Comparar el mismo estado del juego con Pocket Native; separar diferencias
  de datos del juego, recompilación, ejecución de vértices y fragmentos.
- Mantener la semántica general de AddSigned y de Texture3: la prueba no
  justifica cambiarlas para todos los dibujos o todas las GPU.
- Convertir el hallazgo en una corrección con alcance comprobado y validar
  las escenas pendientes en el teléfono. Compilar los APK en GitHub.

Referencias del código: `mh4n/native/src/gpu/fragment/generator.cpp`
(`kColorCombiners`, `WriteTevStage`), `fragment/sampling/sampling.cpp`
(`EmitUnit`), `gpu/cpuvertex/cpu_vertex.cpp` (trazas de entrada/salida),
`gpu/pica/command_processor.cpp` (traza `tev6`) y
`mh4n/native/src/cheats/cheats_step.cpp` (argumento `--cheats`). Las rutas
abreviadas de fragmentos y GPU están bajo `mh4n/native/src/gpu/`.

## Evidencia y límite de recursos

Los logs completos, configuraciones y datos extraídos quedan localmente en
`debug/texture-20270101/`, excluido de Git. No publicar archivos del juego,
bibliotecas recompiladas, volcados ni configuraciones personales. La captura
y el pequeño archivo de prueba están junto a este documento para conservar
evidencia sin depender de `/tmp`.

Los primeros archivos de `/tmp` se perdieron al reiniciar la PC. El usuario
informó que la máquina se bloqueó durante la investigación; no se determinó
la causa. La PC tiene unos 2,7 GiB de RAM y no tiene swap en el entorno
observado. Trabajar con una operación a la vez, lecturas acotadas y sin
compilaciones locales. No volver a cargar la biblioteca de 203 MB para un
análisis que pueda hacerse por fragmentos.

SHA-256 de la evidencia conservada:

```text
ec20648c45fd142804629690a9acdc303a1474766bdc178665a121ad5917ac8d  images/black-2d-probe-20270101.png
8ccc5398aa15853d8e15dd14446b349698936bf7a3d02d58042e8b21923595b6  black-2d-texture-probe.txt
```
