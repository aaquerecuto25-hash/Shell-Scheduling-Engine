# INFORME TÉCNICO DE ARQUITECTURA — FASE I Y FASE II
## Simulador de Kernel, Planificación de CPU y Gestión de Memoria Paginada (MMU)

**Universidad Católica Andrés Bello (UCAB)**  
**Facultad de Ingeniería — Escuela de Ingeniería Informática**  
**Cátedra:** Sistemas Operativos  
**Profesor:** Marcel J. Castro G.  
**Integrantes:**  
- Andrés Querecuto (`aaquerecuto.25@est.ucab.edu.ve`)
- Ángel Bolívar (`asbolivar.24@est.ucab.edu.ve`)

---

### 1. Resumen Ejecutivo
El proyecto implementa en lenguaje C (estándar C11) un núcleo ejecutor simulado en consola compuesto por dos fases integradas sobre una arquitectura multihilo POSIX (`pthread`):
- **Fase I (Shell & Scheduling Engine):** Hilo interactivo CLI no bloqueante, Hilo Motor de CPU con reloj simulado discreto (`clock_ticks`), colas protegidas por mutex y algoritmos de planificación **Round Robin (RR)** y **Shortest Remaining Time First (SRTF)**.
- **Fase II (Unidad de Gestión de Memoria - MMU):** Subsistema de paginación bajo demanda integrado de forma síncrona en cada tick del Hilo Motor, administrando una memoria física de 64 KB dividida en 8 marcos de 8 KB, con conjunto residente fijo de 3 marcos por proceso y algoritmos de reemplazo local **FIFO** y **LRU**.

---

### 2. Arquitectura Concurrente y Desacoplamiento

El sistema mantiene exactamente **2 hilos principales** de ejecución sincronizados mediante exclusión mutua (`pthread_mutex_t` y `pthread_cond_t`):

```
  +-------------------------------------------------------------------+
  |                        HILO CLI INTERACTIVO                       |
  |  Comandos Fase I: create, load, ps, pcb, set_sched, set_speed,    |
  |                   start, pause, gantt, stats, help, exit          |
  |  Comandos Fase II: set_repl, mem, pagetable, pagefaults           |
  +-------------------------------------------------------------------+
                    |                               |
     pthread_mutex  |                               | pthread_mutex
                    v                               v
  +----------------------------------+  +-----------------------------+
  |   COLAS Y ESTADO DEL SCHEDULER   |  |          MMU (RAM)          |
  | - ready_queue / pending_queue    |  | - Frame frames[8] (64 KB)   |
  | - all_processes                  |  | - PageTable* page_tables    |
  | - GanttTracker                   |  | - PageFaultEvent* fault_log |
  +----------------------------------+  +-----------------------------+
                    ^                               ^
     pthread_mutex  |                               | pthread_mutex
                    +---------------+---------------+
                                    |
  +-------------------------------------------------------------------+
  |                    HILO MOTOR DE SCHEDULING                       |
  |  En cada tick:                                                    |
  |   1. Incorporar llegadas pendientes (pending_queue -> ready)      |
  |   2. Seleccionar proceso RUNNING (RR o SRTF)                      |
  |   3. Invocar MMU de forma sincrona: mmu_access_page(pid, idx, t)  |
  |   4. Descontar remaining_time, actualizar Gantt y liberar marcos  |
  |      si el proceso pasa a TERMINATED (mmu_release_process_frames) |
  |   5. Ejecutar Sleep(ms_per_tick) e incrementar clock_ticks        |
  +-------------------------------------------------------------------+
```

#### Desacoplamiento PCB vs. MMU (Principio de Responsabilidad Única)
- El **PCB (`Process` en `include/pcb.h`)** conserva únicamente los atributos de planificación y ciclo de vida (`pid`, `name`, `state`, `priority`, `arrival_time`, `burst_time`, `remaining_time`, `waiting_time`, `turnaround_time`, `response_time`). No almacena arreglos de marcos ni lógica de paginación.
- La **MMU (`include/mmu.h`, `include/page_table.h`)** administra sus propias estructuras independientes y se vincula lógicamente con cada proceso a través de su `PID`.

---

### 3. Estructuras de Datos de la MMU (Fase II)

#### 3.1. Memoria Principal (`MMU` y `Frame`)
Definida mediante constantes fijas de fábrica:
- `RAM_CAPACITY_KB = 64`
- `PAGE_SIZE_KB = 8`
- `TOTAL_FRAMES = 8` (marcos `0..7`)
- `MAX_RESIDENT_FRAMES = 3` (límite máximo fijo de marcos por proceso)

Cada marco físico (`Frame`) almacena:
- `frame_id` (`0..7`), `occupied` (`true/false`), `pid` (dueño actual o `-1`) y `page_num` (página lógica cargada o `-1`).

La estructura global `MMU` agrupa el arreglo `frames[TOTAL_FRAMES]`, la política activa (`REPL_FIFO` por defecto o `REPL_LRU`), la lista enlazada de tablas de páginas (`page_tables`), el historial cronológico (`fault_log_head` / `fault_log_tail`), los contadores globales (`total_refs`, `total_hits`, `total_faults`, `total_replacements`) y su `pthread_mutex_t mutex`.

#### 3.2. Tabla de Páginas (`PageTable` y `PageTableEntry`)
Al crear un proceso con tamaño `tam_kb` y ráfaga `burst_time`:
- Se calcula `total_pages = (tam_kb + 7) / 8` (equivalente a `ceil(tam_kb / 8.0)`).
- Se reserva el arreglo `entries[total_pages]` con `present = 0`, `frame_id = -1`, `load_tick = -1`, `last_used_tick = -1`, `load_seq = 0`.
- Se genera automáticamente la secuencia de referencias `ref_string` de longitud `burst_time` con valores aleatorios en `[0, total_pages - 1]`.

---

### 4. Algoritmos de Reemplazo Local (`FIFO` y `LRU`)

En cada tick en que un proceso está `RUNNING`, se calcula `ref_index = burst_time - remaining_time` y se consulta `mmu_access_page()`:
1. **Page Hit (`present == 1`):** Incrementa `total_hits`, actualiza `last_used_tick = current_tick` (necesario para LRU) y registra el evento.
2. **Page Fault (`present == 0`):** Incrementa `total_faults`:
   - Si `resident_count < 3` y hay un marco libre en RAM (`occupied == false`), asigna ese marco, marca `present = 1`, registra `load_tick`, `last_used_tick` y `load_seq`.
   - Si el proceso ya ocupa sus 3 marcos residentes, ejecuta **reemplazo local** sobre sus propias páginas presentes:
     - **FIFO (`repl_select_victim_fifo`):** Expulsa la página residente con menor `load_tick` (desempate por `load_seq`).
     - **LRU (`repl_select_victim_lru`):** Expulsa la página residente con menor `last_used_tick` (desempate por `load_seq`).
   - La víctima pasa a `present = 0` y la nueva página ocupa su mismo marco físico.
3. **Liberación al Finalizar:** Cuando `remaining_time == 0` y el proceso pasa a `TERMINATED`, `mmu_release_process_frames()` libera todos sus marcos en RAM (`occupied = false`) y limpia sus bits de presencia.

---

### 5. Evidencia de Pruebas de Integración (Módulo 18)

#### Escenario 1: Ejecución Manual y Tablas de Páginas (RR 2 + FIFO)
Comandos ejecutados: `set_sched RR 2`, `set_speed 100`, `create Proc_A 5 32 1`, `create Proc_B 3 16 2`, inspección previa con `pagetable 1` y `pagetable 2`, `start`, `pause` en Tick 3 (`mem` y `pagetable 1`), reanudación con `start` hasta finalizar, y verificación final con `mem` y `pagefaults`.

```text
kernel-cli> pagetable 1
TABLA DE PAGINAS - Proceso: Proc_A (PID: 1)
Tamano: 32 KB | Total Paginas: 4 | Marcos: 0/3
Secuencia Generada (5 ticks): [2, 2, 3, 0, 2]
(Todas las paginas con Bit Presencia = 0 antes de iniciar)

kernel-cli> pause
[Scheduler] Motor pausado en tick 3.
kernel-cli> mem
Marco 00 : [PID 1 - Pag 2]      Marco 04 : [FREE]
Marco 01 : [PID 2 - Pag 1]      Marco 05 : [FREE]
...
Marcos Ocupados: 2 / 8 (25.00%)

Al concluir ambos procesos:
Marcos Ocupados: 0 / 8 (0.00%)
- Total Referencias  : 8
- Page Hits          : 3 (37.5%)
- Page Faults        : 5 (62.5%)
- Total Reemplazos   : 0
```

#### Escenario 2: Carga en Lote (`prueba_mem.txt`) y Reemplazo LRU + SRTF
Archivo [`prueba_mem.txt`](prueba_mem.txt):
```text
# NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB
Job_Alpha, 6, 1, 0, 40
Job_Beta, 4, 2, 1, 24
Job_Gamma, 5, 1, 2, 32
```

Salida verificada con `set_repl LRU`, `set_sched SRTF`, `load prueba_mem.txt` y `start`:
```text
HISTORIAL DE FALLOS DE PAGINA Y REEMPLAZOS:
[Tick 0] PID 1 (Job_Alpha) -> Ref Pag 3 : PAGE FAULT -> Asignado Marco 0
[Tick 1] PID 2 (Job_Beta)  -> Ref Pag 0 : PAGE FAULT -> Asignado Marco 1
[Tick 2] PID 2 (Job_Beta)  -> Ref Pag 2 : PAGE FAULT -> Asignado Marco 2
[Tick 3] PID 2 (Job_Beta)  -> Ref Pag 1 : PAGE FAULT -> Asignado Marco 3
[Tick 4] PID 2 (Job_Beta)  -> Ref Pag 1 : PAGE HIT   -> En Marco 3
[Tick 5] PID 1 (Job_Alpha) -> Ref Pag 0 : PAGE FAULT -> Asignado Marco 1
[Tick 6] PID 1 (Job_Alpha) -> Ref Pag 2 : PAGE FAULT -> Asignado Marco 2
[Tick 7] PID 1 (Job_Alpha) -> Ref Pag 2 : PAGE HIT   -> En Marco 2
[Tick 8] PID 1 (Job_Alpha) -> Ref Pag 1 : PAGE FAULT (Cuota llena) -> REEMPLAZO
  LRU: Sale Pag 3 (Marco 0), Entra Pag 1
[Tick 9] PID 1 (Job_Alpha) -> Ref Pag 4 : PAGE FAULT (Cuota llena) -> REEMPLAZO
  LRU: Sale Pag 0 (Marco 1), Entra Pag 4
[Tick 10] PID 3 (Job_Gamma) -> Ref Pag 3 : PAGE FAULT -> Asignado Marco 0
[Tick 11] PID 3 (Job_Gamma) -> Ref Pag 0 : PAGE FAULT -> Asignado Marco 1
[Tick 12] PID 3 (Job_Gamma) -> Ref Pag 2 : PAGE FAULT -> Asignado Marco 2
[Tick 13] PID 3 (Job_Gamma) -> Ref Pag 2 : PAGE HIT   -> En Marco 2
[Tick 14] PID 3 (Job_Gamma) -> Ref Pag 0 : PAGE HIT   -> En Marco 1

RESUMEN DE MEMORIA:
- Total Referencias  : 15
- Page Hits          : 4 (26.7%)
- Page Faults        : 11 (73.3%)
- Total Reemplazos   : 2
```
Al superar el conjunto residente de 3 marcos en `Job_Alpha`, LRU expulsa exactamente la página cuyo último uso tiene el menor número de tick (`Pag 3` usada en Tick 0 antes que `Pag 0` en Tick 5 y `Pag 2` en Tick 7).

---

### 6. Referencias Bibliográficas
1. Silberschatz, A., Galvin, P. B., & Gagne, G. (2018). *Operating System Concepts* (10th ed.). Wiley.
2. Tanenbaum, A. S., & Bos, H. (2014). *Modern Operating Systems* (4th ed.). Pearson.
3. Kerrisk, M. (2010). *The Linux Programming Interface: A Linux and UNIX System Programming Handbook*. No Starch Press.
4. IEEE and The Open Group. *POSIX.1-2017 Specification: Threads (pthread)*.

---

### 7. Anexo Obligatorio: Declaración del Uso Ético de Inteligencia Artificial
En cumplimiento con las Secciones 7 y 8 de las especificaciones del Proyecto:
- **Herramienta Utilizada:** Antigravity (Google DeepMind / Gemini).
- **Rol Desempeñado:** Asistente de arquitectura, depuración y validación de integración para la extensión modular en C11, pruebas de escenarios y gestión de flujo en GitHub.
- **Prompts Principales Empleados:**
  1. *"Sincroniza el repositorio local con `origin/main` resolviendo cualquier conflicto pendiente y verifica la compilación limpia con `mingw32-make` bajo `-std=c11 -Wall -Wextra -pthread`."*
  2. *"Verifica los módulos 16 (`set_repl`, `mem`, `pagetable`) y 17 (`pagefaults`) contrastando su comportamiento con el flujo síncrono de paginación bajo demanda del enunciado y limpia comentarios innecesarios en `include/` y `src/`."*
  3. *"Ejecuta los Escenarios de Integración 1 (RR 2 + FIFO con pausa en Tick 3) y 2 (`prueba_mem.txt` con LRU + SRTF) verificando la liberación de marcos al finalizar y la expulsión exacta por menor tick de uso en LRU, y documenta la arquitectura de Fase II en `INFORME_TECNICO.md`."*
- **Validación y Pensamiento Crítico:** Todo el código fue compilado sin advertencias en GCC 10.3.0 (`-std=c11 -Wall -Wextra -pthread`), ejecutado contra los casos de prueba reales de Fase I y Fase II, y contrastado manualmente con las fórmulas de cálculo de métricas y trazas de reemplazo exigidas por la cátedra.
