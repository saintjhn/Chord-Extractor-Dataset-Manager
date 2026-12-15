# Chord Extractor Dataset Manager 1.1.0

[Descargar Windows x64](downloads/DatasetManager-1.1-Win64.zip) · [SHA256](downloads/SHA256.txt)
Aplicación local independiente para Windows 10 y 11 x64. Descomprime el ZIP y abre ChordDatasetManager.exe. Binario sin firma digital. No requiere instalación, Python, GPU, DAW, modelo ni conexión. Utiliza CPU y procesa una carpeta cada vez. Para evitar sincronizaciones externas elige un destino fuera de OneDrive, Dropbox o Git.

## Inicio

1. Elige la carpeta WAV, la de MIDI o ambas. Pueden coincidir. Selecciona un destino existente. Los originales se leen sin modificarlos.
2. Pulsa **Iniciar** en **Solo inventario**. Revisa el resumen y las posibles incidencias antes de generar audio. La aplicación recorre subcarpetas hasta 64 niveles y omite resultados propios marcados con .ce-dataset.
3. En una segunda ejecución elige entre 1 y 3 WAV por MIDI. Empieza por una carpeta pequeña. Calcula 2,65 MB por minuto y variante, más las referencias. Cada ejecución crea una carpeta CE-Dataset nueva sin reutilizar resultados anteriores. Cancelar conserva los grupos terminados.
4. **Evaluar → High Accuracy** es opcional y consume más CPU. Ejecuta High Accuracy sobre cada WAV generado de 0,5 a 600 segundos. Usa el motor del proyecto integrado en la aplicación. No requiere abrir el VST3.
5. Pulsa **Abrir destino**. Para revisar resultados en el chat comparte únicamente el nuevo archivo **resumen.json**. El inventario contiene rutas privadas.

## Reutilizar un dataset existente

En **Archivos MIDI** elige la carpeta CE-Dataset que contiene el archivo pares.jsonl original de la versión 1.0 o 1.1. Selecciona **Reutilizar pares** y elige un destino para el informe. La carpeta Audio WAV se ignora. La aplicación valida las rutas relativas generadas por Dataset Manager, las referencias MIDI y el formato y duración de cada WAV. Activa High Accuracy o 4 modos para repetir la medición. Los errores se registran por número de fila. Los informes nuevos no contienen copias de los pares.

El resumen incluye segundos MIDI, bytes de WAV por variante (sin referencias ni sistema de archivos), composiciones por partición, precisión y sensibilidad. En reutilización, wav y segundos_wav quedan a cero porque solo se leen los pares sintéticos. Los auxiliares AppleDouble y archivos ._ sin cabecera musical con un original asociado se contabilizan aparte. Un ._ con cabecera musical se procesa normalmente.

## Comparación de cuatro modos

En Windows pulsa **Evaluar** hasta ver **4 modos**. Se usa el modelo Basic Pitch instalado para el usuario del plugin y ONNX Runtime x64 junto al ejecutable. La evaluación neuronal es opcional. Para compilar con las DLL, añade `-DCE_ORT_DIR="C:/ruta/onnxruntime/lib"` al comando de configuración de CMake. El modelo no se descarga automáticamente.

Cada WAV de 0,5 a 600 segundos se analiza con Fast y High Accuracy. Una sola transcripción neuronal alimenta AI Notes y Hybrid. Los cuatro modos usan la misma referencia MIDI y los mismos instantes cada 80 ms. En AI Notes se puntúan las notas transcritas y en el resto las notas de la pista de acordes. Las pistas independientes de bajo y melodía quedan fuera. Esta medida depende también del tipo de salida y no indica la exactitud de nombres de acordes.

Los campos originales del resumen conservan High Accuracy. En `modos`, `f1` agrega los recuentos de cada modo y `f1_pareado_por_composicion` promedia primero variantes y después composiciones en las que los cuatro modos terminaron. Si falta la IA se conserva el DSP, se informa en `fallos_evaluacion` y la ejecución devuelve código 1. Un valor nulo indica ausencia de medición. Para probar con el modelo instalado en Windows añade `--neural` al comando de pruebas.

## Métricas musicales por modo

Los siguientes campos de `modos` acumulan observaciones de los pares evaluados por cada motor. Antes de comparar, comprueba los contadores de evaluaciones y fallos. Las medidas por fotograma usan pasos de 80 ms. Se informa un valor nulo cuando falta el denominador.

- `acordes_conjunto_exacto` mide F1 de conjuntos simultáneos de al menos tres clases de altura distintas. La coincidencia exige todas las clases, sin distinguir inversiones ni duplicados de octava. No se infieren nombres de acordes de referencia.
- `bajo_minimo_hasta_midi_52` usa como aproximación la nota activa más grave hasta MIDI 52 incluido. En AI Notes se aplica el mismo criterio. En DSP y Hybrid se usa la pista de bajo generada. Se compara la clase de altura y se cuentan por separado los aciertos de octava en `bajo_octava_correcta`. Una guitarra grave puede confundirse con un bajo.
- `octavas` empareja notas por clase de altura, priorizando alturas MIDI idénticas. La tasa de error se calcula sobre notas emparejadas. Omisiones y notas extra se reflejan en las métricas de detección.
- `ataques_100ms` compara inicios de la transcripción o pista de acordes con los del MIDI de referencia. Se agrupan duplicados simultáneos de la misma clase. Se emparejan por orden temporal una sola vez dentro de ±100 ms. `error_absoluto_ms` y `desfase_medio_ms` solo incluyen parejas válidas. Un desfase positivo indica retraso. El F1 de ataques refleja también los ataques sin pareja. Se evalúa la detección antes de exportar, sin medir la latencia del DAW.

Prueba aislada con `cmake --build build-dataset --config Release --target dataset_metrics_test` y `build-dataset/Release/dataset_metrics_test.exe`.

## Resultados

- resumen.json contiene recuentos, duración WAV, duplicados, errores y métricas agregadas. Un pico máximo indica amplitud desde 0,9999 y no demuestra distorsión. F1 es nulo cuando no hay observaciones puntuables.
- inventario.jsonl contiene una línea JSON por registro, con rutas, medidas de audio, tempo inicial, número de notas o incidencias. WAV y MIDI se tratan como colecciones independientes incluso si sus nombres coinciden.
- pares.jsonl vincula cada sintetizado con su referencia mediante rutas relativas. Las particiones train, validation y test se asignan por huella de alturas y tiempos redondeados a muestras, aproximadamente 80/10/10. Las variantes comparten partición. Se conserva el primer MIDI de cada grupo, ignorando diferencias de velocidad de ataque y canal. Versiones transpuestas o a distinto tempo pueden caer en grupos diferentes. Revisa la separación por composición antes de entrenar.
- Cada grupo contiene reference.mid, notes.csv con inicio y fin en muestras y de uno a tres WAV mono PCM16 a 22 050 Hz. Timbres sintéticos de onda senoidal, cuerda pulsada y sonido sostenido con armónicos. El MIDI de referencia emplea 120 BPM y 11 025 PPQ para que cada tick represente una muestra, conservando el tiempo real incluso con cambios de tempo. Usa el CSV si otro programa reduce el PPQ. No se conserva la instrumentación.
- El F1 compara conjuntos de clases de altura de las notas del MIDI frente a las notas de los acordes estimados cada 80 ms, acumulando verdaderos positivos, falsos positivos y omisiones. No mide octavas, precisión de ataques, detección del bajo, rendimiento de Hybrid ni calidad sobre mezclas reales.

MIDI SMF 0/1 con PPQ, hasta 32 MiB, 1024 pistas, 300 000 notas y una hora. Excluye canal 10, pedal, bend y automatizaciones. Evita archivos con notas sin cierre. La síntesis rechaza notas fuera de banda o inferiores a una muestra. Para estudiar errores revisa los registros con el campo error. Si faltan permisos de lectura o escritura puede detenerse una ejecución.

La herramienta prepara y evalúa datos. No modifica ni entrena el modelo instalado. Utiliza material autorizado para este uso.

## Compilación y pruebas

Desde la raíz del repositorio con Visual Studio 2022, CMake y Python opcional para pruebas.

```powershell
cmake -S DatasetManager -B build-dataset -A x64
cmake --build build-dataset --config Release
python DatasetManager/test_manager.py build-dataset/Release/ChordDatasetManager.exe
```

Para automatizar, el ejecutable admite cinco argumentos posicionales. Carpeta WAV, carpeta MIDI, destino, variantes entre 0 y 3 o modo 4 para reutilizar pares desde la segunda ruta y evaluación 0 (desactivada), 1 (High Accuracy) o 2 (cuatro modos). Una ruta de entrada vacía desactiva esa fuente. El proceso devuelve 0 si terminó sin errores, 1 si hay errores o no hay entradas válidas, 2 si se canceló. En Windows espera al proceso antes de leer el informe.
Motor incluido desde saintjhn/Chord-extractor (07973ec). La compilación utiliza la copia local de Source y vendor.
