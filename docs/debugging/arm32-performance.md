# Rendimiento ARM32 antes del merge de upstream

Rama `perf/arm32-before-upstream`, base `51eaa59`. La biblioteca USA
1.3.0 existente sigue siendo válida: no incorporar el merge `ec75be8`,
que requiere generar otra biblioteca. Compilar exclusivamente en GitHub.

## Evidencia del Redmi 9A

PowerVR Rogue GE8320, Android 11, Vulkan, resolución interna 1x, sombras
desactivadas, pantalla táctil oculta. En el pueblo, el contador mostró
18 FPS / 56.8 ms a 31 °C. El registro de otra sesión larga mostró
16–18 FPS, sin limitación térmica reportada, a 32–34 °C; hilo del juego
aproximadamente 0.8 núcleos y renderizador 0.65 núcleos. Es carga sostenida,
además de compilaciones iniciales de shaders. No prueba por sí sola que
la GPU tenga tiempo libre: este controlador no ofrece timestamps Vulkan.

Los registros originales y trazas quedan en `debug/texture-20270101/`,
ignorado por git. `perf-measure.log` corresponde a un relanzamiento sin
variables de entorno: no usarlo como evidencia de diagnósticos apagados.
`perf-usb-quiet.log` sí registra las variables de diagnóstico a cero.

## Primeros cambios

* Los cinco presupuestos de diagnóstico 2D pasan a cero por defecto.
  Se conservan las variables para activarlos. Evita lecturas sincronizadas
  y registros durante el arranque; no se atribuye a esto toda la caída sostenida.
* ARM32 ajusta solamente RMode del FPSCR directamente, omitiendo la
  escritura cuando ya coincide. Conserva FZ/DN y los bits de estado,
  como la ruta anterior de `fesetround`. La biblioteca existente sigue
  manejando FZ en software. No se modifica el ABI del juego.

La prueba `arm32_fpscr_test.cpp` se compila con el NDK en GitHub. Ejecutar
el artefacto en el teléfono antes de dar por validada esta optimización:
32 combinaciones comprueban redondeo VFP real y conservación de FPSCR.
Los FPS después del cambio siguen pendientes de medir.

## Medición repetible

Conservar `launch.txt` y añadir una única línea, sin duplicar `env=`:

```text
env=MH4N_SPRITE_LOG=0 MH4N_STREAM_LOG=0 MH4N_TEX_LOG=0 MH4N_SPRITE_READBACK=0 MH4N_STREAM_READBACK=0 MH4N_GPU_COUNTERS=120 MH4U_PRESENT_STATS=1
```

Arrancar directamente `com.mh4u.native/com.mh4u.port.GameActivity`.
La actividad de selección de carpeta puede reescribir `launch.txt`;
confirmar las variables en el principio del registro de cada sesión.
Comparar la misma escena con caché caliente y los mismos ajustes.
No usar `MH4N_GPU_TIME=1`: espera a la GPU en cada VBlank y altera la prueba.
El modo Rogue mantiene la compilación síncrona: activar la lista concurrente
reintroduce cierres documentados del controlador y no es una optimización validada.
