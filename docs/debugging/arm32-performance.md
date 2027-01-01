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
Rogue mantiene la compilación en el hilo del renderizador. La lista se restaura
antes de dibujar, sin workers de compilación; activar la lista concurrente con
`MH4U_POWERVR_LIST=1` sigue siendo una prueba no validada que puede cerrar el controlador.

## Optimización del render sin regenerar la biblioteca (2027-01-01)

La biblioteca Android conserva el identificador `56e7017a868192b1`. No se cambia
el recompilador, su runtime, los hooks ni el ABI; basta con actualizar el APK.
La compilación del APK y las pruebas C++ se ejecutan exclusivamente en GitHub.

* **Vértices residentes (opt-in):** `MH4N_VERTEX_CACHE_MB=4` reserva 4 MiB delante del ring de vértices y
  otros 4 MiB para su copia de comprobación en CPU. Los buffers contiguos de
  al menos 256 bytes se reutilizan, también en los dibujos con fix-up pull.
  Se comparan todos sus bytes antes de cada uso: una escritura guest sin flush
  también se detecta. Las páginas conservan las versiones que siguen en uso
  por la GPU; una caché llena vuelve al streaming, sin esperar ni sobrescribirlas.
  No se guardan resultados de sombreado ni se elimina el fix-up de quaterniones.
  El valor predeterminado es 0; acepta 0–16 MiB. Las altas añaden una copia de
  comprobación y no se ha medido una mejora en el teléfono.
  Los contadores son `vertex_cache_hits`, `vertex_cache_misses` (altas admitidas)
  y `vertex_cache_saved_bytes`. La comparación cuesta CPU: medir la ganancia,
  especialmente en escenas con geometría que cambia en cada cuadro.
* **Manifiesto de pipelines en Rogue:** se conserva la lista y se recompila
  en el propio hilo del render antes de empezar a dibujar, sin ubershader ni
  workers compilando durante el render. Se priorizan hasta 1024 claves por uso;
  el presupuesto predeterminado de precarga es 8000 ms (una compilación ya
  empezada puede rebasarlo). Lo restante se compila al primer uso.
  `MH4N_PIPELINE_WARM_MS=0` conserva el manifiesto pero omite la precarga;
  `MH4U_POWERVR_LIST=0` recupera el modo anterior sin manifiesto.
  Se reutilizan las cachés existentes; el primer arranque todavía aprende las
  claves que no habían sido guardadas. Las escenas nuevas aún pueden pausar.
  El blob del driver se captura en el hilo del renderer al pausar por menú o
  segundo plano, y al cerrar. El escritor recibe bytes y no llama Vulkan en
  paralelo. Así no depende solamente de un destructor que Android puede no
  ejecutar. El manifiesto y SPIR-V se guardan periódicamente.
* **Precisión de colores (opt-in):** `MH4N_FRAGMENT_MEDIUMP=1` permite `mediump` en las variables
  de color del combinador. Coordenadas, profundidad, tablas y cálculo de índices
  mantienen su precisión. Es RelaxedPrecision de SPIR-V: no garantiza que el
  driver elija FP16 ni que duplique la velocidad. Revisar diferencias de color
  y alpha test en el teléfono. Highp es el valor predeterminado y su texto GLSL
  vuelve a ser idéntico al anterior a este experimento: incluso añadir una macro
  vacía cambia el hash de la caché SPIR-V y obliga a repetir compilaciones.
* **Memoria del ring de vértices:** Android ARM32 PowerVR integrado prefiere
  un tipo visible y cacheado por CPU para vértices/índices solo si el dispositivo
  realmente lo ofrece. Uniforms, tablas y staging conservan su política anterior.
  Si falla la asignación se reintenta con el heap de upload. Las líneas `rhi: ring`
  indican tipo de memoria, coherencia, caché y fallback reales.
  `MH4N_RING_MEMORY=device` recupera upload; `host` fuerza el experimento
  para los rings que no son staging. La ganancia de CPU y el coste de flush
  no coherente siguen pendientes de comparar en el teléfono.

Las pruebas nuevas comprueban cambios guest sin flush, padding, agotamiento,
reciclaje y extensión de vida de páginas al reutilizarlas; prefijo del ring
intacto al dar la vuelta; precarga sin compilación en otro hilo; generación
SPIR-V con precisión relajada; y píxeles del renderizador tras reutilizar y
cambiar una malla. CI ejecuta además las regresiones existentes de vértices,
shaders, TEV, composición y pipelines sobre Vulkan por software. Esto no
sustituye una prueba del controlador PowerVR ni una medición de FPS en el Redmi.

No se aplica `-O2` a la biblioteca ya generada: requeriría recompilarla.
El desacoplamiento adicional del reloj y quitar el
fix-up de iluminación necesitan validar lecturas de targets, geometría y
sincronización; no se fuerzan a partir de trazas de escenas distintas.
La GPU del Redmi carece de timestamps en Vulkan: los tiempos CPU y las esperas
no bastan para concluir que la GPU tiene capacidad libre.

Para comparar, mantener escena, resolución, sombras y pantalla oculta iguales.
Probar dos sesiones para que el manifiesto aprenda la primera y se precargue
en la segunda; conservar las variables de medición de la sección anterior.
Anotar FPS/tiempo de cuadro y guardar el log con los tres contadores de caché,
la línea `fragment colours` y la línea `serial warmup`. Una comparación A/B
puede añadir a la misma línea `env=`:

```text
MH4N_VERTEX_CACHE_MB=0 MH4N_FRAGMENT_MEDIUMP=0 MH4U_POWERVR_LIST=0
```

Quitar esas tres asignaciones conserva highp y streaming de vértices por defecto,
y vuelve a activar la precarga serial del manifiesto.


## Salto de cuadros opcional

Gráficos → Salto de cuadros (experimental), guardado como [Graphics] FrameSkip
(0–3) en mh4u-app.ini. Se aplica al guardar sin reiniciar y viene desactivado.
1 dibuja una imagen principal y omite una; 2 omite dos; 3 omite tres. Es un ciclo
fijo, no un detector automático de atraso. El reloj, las interrupciones, las
transferencias de memoria y los dibujos a targets auxiliares siguen funcionando.
Puede aliviar el hilo de render y la GPU, con menos imágenes distintas por segundo;
no garantiza que el juego alcance el 100 % de velocidad.

Solo se activa en Vulkan después de reconocer la alternancia de pantallas y
conservar una imagen compartida completa. La imagen completa anterior se muestra
durante los turnos omitidos, sin el timeout del mecanismo de shaders pendientes.
El render conserva los dirty flags de registros, shaders, uniforms y tablas de
los dibujos omitidos para el siguiente dibujo ejecutado. Al cambiar el nivel
se reinicia el ciclo dibujando un turno. Los contadores frames_skipped y
frame_skip_draws permiten comprobar que realmente omite trabajo;
frame_skip_copies_avoided cuenta las copias de presentación ahorradas. El log
informa sin variables extra si espera una imagen completa o un target compatible,
y muestra totales de trabajo omitido de forma espaciada. El source se toma de la
transferencia que realmente seleccionó el target más reciente y compatible,
y la imagen completa se reutiliza antes de asignar o dibujar una copia upright.
Cambios de tamaño, formato o topología reinician el ciclo. Se mantiene
el render de targets auxiliares; efectos que reutilicen el target principal
pueden necesitar desactivar esta opción. Requiere prueba visual en el teléfono.

El fallo de pruebas de 7f3c432 era una comparación imposible en el diagnóstico
TEV existente: la máscara descartaba un nibble que la comparación exigía distinto
de cero. Se corrige para buscar 0eef0e?f, conforme al texto del diagnóstico.
El APK de ese commit sí terminó correctamente; falló el job de regresiones.

## Resultado del teléfono y siguiente medición

La prueba del usuario con Vulkan y salto 1–2 sigue por debajo de 20 FPS, con
cámara lenta y pausas peores al cargar modelos o áreas. No hay una mejora de
FPS validada. Los cambios de precisión invalidaban los shaders ya calientes y
guardar el blob solo en el destructor podía perder compilaciones entre sesiones.
Ambas regresiones se corrigen; una escena nunca vista todavía puede compilar
pipelines de forma síncrona en este driver.

La investigación de capacidades y los límites de la evidencia están en
[Redmi 9A Vulkan](redmi-9a-vulkan.md). Para validar 30 FPS reales, medir la misma
escena con salto desactivado: el trabajo debe entrar sostenidamente en 33.3 ms.
Con salto, medir por separado velocidad del juego e imágenes distintas, además
de pausas al entrar por primera y segunda vez en un área. El contador de FPS
del HUD cuenta avances de game_frame, también cuando se repite la imagen.
