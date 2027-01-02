# Redmi 9A: Vulkan y presupuesto de cuadro

Investigación del 1 de enero de 2027 para `perf/arm32-before-upstream`.

Los logs del teléfono entregados en `MH4U.zip` identifican PowerVR Rogue GE8320,
Vulkan 1.1.131, driver 1.13@5776728, vendor `0x1010`, device `0x22104018` y
Android 11 ARM32. Los tres logs contienen la misma lista de 52 extensiones.
La sesión principal comienza el 1 de enero de 2027 a las 10:39:15, con
resolución interna 2x y sin precarga ni configuración FrameSkip: sirve para
verificar capacidades, pero no mide el rendimiento de los APK nuevos.

Las extensiones relevantes ofrecidas incluyen `VK_KHR_push_descriptor`,
`VK_KHR_descriptor_update_template`, `VK_KHR_shader_float16_int8`,
`VK_KHR_16bit_storage`, `VK_EXT_pipeline_creation_feedback` y
`VK_EXT_index_type_uint8`. Ofrecer una extensión no significa que todos sus
feature bits estén activos. El renderer ya habilita índices uint8, scalar
block layout y las extensiones Android de imágenes/fences compartidos.
No aparecen timeline semaphore, dynamic rendering, graphics pipeline library
ni extended dynamic state. El probe confirma que no hay geometry shader ni
timestamps en la familia de cola.

El único heap declara 3807 MiB. Los tipos son:

| Tipo | Propiedades |
| --- | --- |
| 0 | Device local |
| 1 | Device local, host visible, host coherent |
| 2 | Device local, host visible, host cached; no coherente |

Esto confirma que el experimento de vértices cacheados tiene un tipo compatible
en este teléfono y que debe mantener los flush explícitos. Las reservas del ring
no coherente ocupan átomos de caché completos, incluso con commits parciales, para
que un flush posterior no alcance datos que la GPU todavía usa. No prueba una ganancia.

## Qué consultar en el propio dispositivo

La aplicación ya registra al arrancar, en `backend/core/device.cpp`:

* `rhi: device extensions offered`: extensiones del dispositivo y sus líneas
  de continuación.
* `rhi: device extensions enabled`: las que realmente habilitó el renderer.
* `rhi: caps`: las capacidades que sobrevivieron a las máscaras y creación.
* `rhi: memory heaps` y tipos: visibilidad, coherencia y caché de CPU.
* Vendor, device, versión del driver y UUID de la caché de pipelines.

Ese bloque verifica las capacidades del Redmi en vez de asumirlas por el chip.

## Decisiones de render

| Capacidad | Política |
| --- | --- |
| Instancia/dispositivo Vulkan 1.1 | Fences y SPIR-V 1.3. Core timelines solo si ambos negocian 1.2 y existen sus funciones. |
| Imágenes compartidas Android | Se solicitan sus extensiones y se comprueba disponibilidad; salto de cuadros requiere una imagen compartida completa retenida. |
| Precisión de 16 bits | RelaxedPrecision es experimental; no demuestra soporte ni uso de aritmética FP16. Highp conserva la fuente y las cachés anteriores. |
| Push descriptors | No se incorpora una ruta sin medir: texturas y UBO ya reutilizan descriptor sets. Consultar `set1_writes` antes de sustituirlos por comandos por dibujo. |
| Memoria de buffers | En Android ARM32 PowerVR integrado, preferir memoria CPU cacheada para vértices/índices si existe. Mantener uniforms, tablas y staging en su política anterior; comprobar flags reales en `rhi: ring` y medir el coste de flush. Fallback de asignación y override `MH4N_RING_MEMORY=device` disponibles. |
| Compilación Rogue | Precarga y compilaciones en el renderer; el escritor de caché no entra en Vulkan. Persistir al pausar evita depender del cierre normal del proceso. |

La corrección de salto elimina el pase upright de una imagen que iba a
descartarse y usa el target realmente seleccionado por la transferencia. Se
mantienen las copias guest, efectos GX y targets auxiliares. No se elimina
la corrección de signos de quaterniones ni se cambian los tiempos del juego.

## Recomendaciones del fabricante consultadas

Las guías de Imagination explican el coste de cambiar de render target,
recomiendan conservar pipelines entre sesiones, reutilizar allocations y
seleccionar memoria según el acceso. No atribuyen una ganancia automática
al número de extensiones. Se consultaron estas fuentes primarias:

* [Pipelines](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/optimising-pipelines.html).
* [Render passes y subpasses](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/using-render-passes-and-sub-passes.html).
* [Tipos de memoria](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/available-memory-types-in-vulkan.html).
* [Descriptor sets](https://docs.imgtec.com/performance-guides/graphics-recommendations/html/topics/using-descriptor-sets-on-powervr.html).

## Criterio de éxito

30 FPS reales requieren 33.3 ms sostenidos por imagen sin salto. Debe medirse
en el teléfono, con la misma escena y configuración, separando primera visita
y visitas con caché caliente. CI por software comprueba corrección y fallbacks;
no mide el rendimiento del GE8320. La biblioteca del juego conserva
`56e7017a868192b1`; estos cambios actualizan solamente la app.
Los 33 casos de TEV se ejecutan individualmente en CI, con el mismo límite por
caso y las mismas comprobaciones de píxeles, en vez de compartir un límite
acumulado de cinco minutos en el renderer por software.

## Siguiente prueba: reutilizar vértices sin duplicar sus datos

La captura `mh4u-log (3).txt` identifica el APK `30afbf90fa`, Vulkan, 1x y
FrameSkip 0. Hay nueve muestras con al menos 300 dibujos; la mediana de
`draw_us` es 33.381 ms. La muestra que coincide con ella (VBlank 3540)
registra `vtx_us=14136` y `compose_us=7014`. Son partes del total y pueden
incluir esperas: no equivalen a timestamps de GPU. El log no identifica
cuáles son las muestras de la conversación con el NPC.

En Android ARM32 PowerVR se reserva ahora un prefijo de 4 MiB para vértices
residentes, únicamente si la asignación real es host-cached. Las comprobaciones
exactas comparan el guest con ese prefijo mapeado; un miss escribe allí una
sola vez y un hit evita la copia y el flush. También se reutilizan los buffers
de atributos constantes. Las páginas siguen protegidas por la finalización
de las submissions; una página ocupada provoca streaming, no una espera.
`MH4N_VERTEX_CACHE_MB=0` restaura el streaming. Si falla la asignación o no
es cacheada, se mantiene esa ruta. No cambian shaders ni la biblioteca del juego.

La ganancia de FPS de este cambio aún necesita medirse en el Redmi. Los
pipelines nunca vistos siguen compilándose en el hilo del renderer; no se
activa compilación concurrente en el driver Rogue.

CI ejecuta todos los casos TEV con sus oráculos de píxeles. Las pruebas de
un único dibujo seleccionan explícitamente el proveedor síncrono, para no
confundir un dibujo diferido por compilación asíncrona con píxeles incorrectos.
Después se repiten los casos nativos con caché residente y mediump habilitados.
El APK solo se compila tras pasar ambas rondas; los artefactos expiran en un día.

## Medición de `b470e6a619` y siguiente prueba de vértices

En `mh4u-log (1).txt`, sección `this session`, el Redmi confirmó la caché
residente de 4 MiB en memoria tipo 2, no coherente, con granularidad 1.
Vulkan, 1x (536×240), FrameSkip 0. El arranque incluyó 8,086 s de precarga
serial y el menú pausó el juego de 0:57 a 1:05. La misión comenzó en 1:49.
Entre 2:01 y 3:01 se mostraron 926 cuadros (15,4 FPS), con p50 de 47,6 ms,
p90 de 88,6 ms y 47 intervalos de más de 100 ms. `mh4n-render` consumió
0,91 núcleos y `mh4u-game` 0,63. Esto no mide la ocupación de la GPU.
El p99 cae en el último grupo del histograma de `app_native/diag.cpp`
(≥128 ms), que devuelve el máximo; no se debe interpretar como un p99 exacto.
`gpu_counters=0` impide comparar aciertos de caché o `vtx_us` con la prueba anterior.

La siguiente prueba conserva la reserva completa en el ring, pero no pide al
driver que sincronice desde la CPU los cuaterniones e índices escritos por la
GPU. Si la CPU precarga índices (`MH4N_PULL_PREFILL=1`, predeterminado en Mali),
se mantiene la sincronización completa. Los dibujos sin índices que residen
íntegramente en el prefijo no reservan espacio de streaming. Los mensajes de
ajuste de LOD (1454 líneas en esta captura) se espacian sin cambiar el muestreo.

Para comparar, activar **Renderer counters** en Gráficos → Avanzado y reiniciar
el juego en **ambas** versiones. Repetir la misma ruta en la misma misión con
la caché caliente, sin abrir el menú durante al menos un minuto completo de
`[perf]`. Comparar `draw_us`, `vtx_us`, `compose_us`, `pull_vertices` y
`vertex_cache_hits/misses` entre muestras de carga similar. Los nuevos contadores
`vertex_resident_draws` y `pull_flush_skipped_bytes` indican dibujos sin reserva
de streaming y bytes excluidos del rango solicitado antes del redondeo a átomos,
no tiempo ahorrado. El efecto en FPS sigue pendiente de medir en el teléfono.

## Resultado de `96149a0eff` y prueba combinada

El usuario sigue viendo **17–20 FPS al caminar**. En las cinco muestras de aldea
con al menos 300 dibujos de `mh4u-log (3).txt`, la mediana de `draw_us` fue
35,103 ms, con 15,152 ms de vértices y 8,470 ms de composición. La mediana de
`pull_vertices` fue 101166 frente a 75027 antes: no era una carga idéntica.
El parche redujo el rango sincronizado, sin una ganancia perceptible.

La prueba combinada conserva la biblioteca `56e7017a868192b1` y el compilador
serial de Rogue. En el Redmi usa una invocación del pase de signos por triángulo,
reutiliza la lista de índices y su tabla en las mismas páginas protegidas que los
vértices y evita construir una clave de shader de respaldo que no se usa. No
reutiliza resultados que dependan de los uniformes. Con Vulkan ARM32 Rogue a
30 FPS o menos la cola de dos imágenes cuenta intercambios de la pantalla
superior, con la protección existente de VBlanks inactivos. Para aislar estos
cambios, `MH4N_PULL_TRIANGLES=0`, `MH4N_PULL_INDEX_CACHE=0` y
`MH4N_RENDER_QUEUE_SWAPS=0` restauran cada ruta anterior independientemente.

Una sola sesión: con contador de FPS y Renderer counters activos al arrancar,
caminar por la misma zona 30 s sin salto, cambiar Salto de cuadros a Automático
(valor 4) y repetir. El modo automático solo puede omitir un turno seguido, con
una imagen completa disponible; no modifica el reloj. La tasa del objetivo es
el número de cambios del contador del juego por segundo respecto al límite
configurado, no una medición del tiempo simulado. Los FPS del panel Android y
`top_fps` cuentan cambios de imagen superior presentados por SDL, no refrescos
físicos del panel ni imágenes interpoladas. Excluir ventanas de menú y carga.

`GPU.DisplayMem: window` suma todos los VBlanks del intervalo. `active` cuenta
los que tuvieron dibujos, no los cuadros presentados; `prepare_us` y `upload_us`
son temporizaciones dentro del trabajo de vértices y no deben sumarse a `draw_us`.
`GPU.Queue: window` separa el bloqueo por cola llena de las demás esperas de
sincronización. Las esperas terminadas en cada ventana y el tiempo del renderer
se solapan. No hay lecturas extra de timestamps de la GPU.
