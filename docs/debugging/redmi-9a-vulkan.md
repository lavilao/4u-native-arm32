# Redmi 9A: Vulkan y presupuesto de cuadro

Investigación del 1 de enero de 2027 para `perf/arm32-before-upstream`.

Los reportes del teléfono identifican PowerVR Rogue GE8320, Vulkan 1.1.131,
driver 1.13@5776728 y Android 11 ARM32. Los resúmenes adjuntos no contienen
el listado de extensiones ni los flags de cada tipo de memoria. Una lista
de otro teléfono con el mismo chip no demuestra las capacidades de este driver.

## Qué consultar en el propio dispositivo

La aplicación ya registra al arrancar, en `backend/core/device.cpp`:

* `rhi: device extensions offered`: extensiones del dispositivo y sus líneas
  de continuación.
* `rhi: device extensions enabled`: las que realmente habilitó el renderer.
* `rhi: caps`: las capacidades que sobrevivieron a las máscaras y creación.
* `rhi: memory heaps` y tipos: visibilidad, coherencia y caché de CPU.
* Vendor, device, versión del driver y UUID de la caché de pipelines.

Ese bloque del informe de diagnóstico es necesario para una evaluación exacta
del Redmi. No se asume que una extensión exista por el nombre de la GPU.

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
