// ============================================================================
// MODULO 4 (Fase I) + MODULO 14 (Fase II): Integracion Sincrona de la MMU
// Issue #19 - Flujo sincrono por tick: seleccion CPU -> acceso MMU -> burst
// ============================================================================

#include "cpu_scheduler.h" // Incluye estructura CpuScheduler y funciones de MMU

#ifdef _WIN32              // Si se compila en entorno Windows nativo
#include <windows.h>       // Incluye Sleep() de Win32
#endif

// Ejecuta una pausa real de 'ms' milisegundos segun el sistema operativo
static void sleep_ms(int ms) {
    if (ms <= 0) return;          // No duerme si el tiempo es menor o igual a 0
#ifdef _WIN32                     // En Windows usa Sleep en milisegundos
    Sleep((DWORD)ms);             // Suspende el hilo actual durante ms milisegundos
#else                             // En sistemas POSIX (Linux, macOS, WSL) usa nanosleep
    struct timespec ts;           // Estructura de tiempo segundos + nanosegundos
    ts.tv_sec  = ms / 1000;       // Calcula parte entera en segundos
    ts.tv_nsec = (ms % 1000) * 1000000L; // Convierte el resto a nanosegundos
    nanosleep(&ts, NULL);         // Duerme la fraccion exacta especificada
#endif
}

// Duerme total_ms en bloques cortos para responder rapido a 'exit' (stop_requested)
static void sleep_ms_interruptible(CpuScheduler* s, int total_ms) {
    int elapsed = 0;                                         // Acumulador de milisegundos dormidos
    const int step = 50;                                     // Tamano maximo de cada tramo (50 ms)
    while (elapsed < total_ms) {                             // Mientras falte tiempo por dormir
        pthread_mutex_lock(&s->ctrl_mutex);                  // Bloquea mutex de control
        bool stop = s->stop_requested;                       // Verifica si pidieron salir del sistema
        pthread_mutex_unlock(&s->ctrl_mutex);                // Libera mutex de control
        if (stop) break;                                     // Aborta la espera inmediatamente si hay salida

        int chunk = (total_ms - elapsed < step) ? (total_ms - elapsed) : step; // Calcula tramo
        sleep_ms(chunk);                                     // Duerme el tramo corto
        elapsed += chunk;                                    // Suma al tiempo transcurrido
    }
}

// Funcion principal ejecutada por el Hilo Motor de Scheduling (CPU + MMU sincrona)
static void* scheduler_thread_func(void* arg) {
    CpuScheduler* s = (CpuScheduler*)arg; // Recupera el puntero al motor de simulacion
    Process* running = NULL;              // Proceso actualmente en CPU (NULL = IDLE)
    int ticks_on_cpu = 0;                 // Ticks consecutivos que lleva 'running' en CPU (para RR)

    while (1) { // Bucle infinito de ticks hasta que se solicite detencion
        pthread_mutex_lock(&s->ctrl_mutex);                  // Bloquea control del motor
        if (s->stop_requested) {                             // Comprueba peticion de parada
            pthread_mutex_unlock(&s->ctrl_mutex);            // Libera mutex antes de salir
            break;                                           // Sale del bucle del motor
        }
        while (s->paused && !s->stop_requested) {            // Si el usuario ejecuto 'pause'
            pthread_cond_wait(&s->ctrl_cond, &s->ctrl_mutex); // Espera eficiente sin consumir CPU
        }
        if (s->stop_requested) {                             // Revisa si se solicito salir mientras pausado
            pthread_mutex_unlock(&s->ctrl_mutex);            // Libera mutex
            break;                                           // Termina el hilo
        }
        int tick = s->clock_ticks;                           // Lee el tick simulado actual
        pthread_mutex_unlock(&s->ctrl_mutex);                // Libera mutex de control

        // Admite procesos en estado NEW cuyo arrival_time ya alcanzo el tick actual
        if (s->pending_queue) {
            Process* arrived;                                // Puntero temporal al proceso admitido
            while ((arrived = queue_extract_arrived(s->pending_queue, tick)) != NULL) {
                if (s->all_processes) queue_lock(s->all_processes);   // Protege modificacion de estado
                arrived->state = PROCESS_STATE_READY;                 // Cambia estado NEW -> READY
                if (s->all_processes) queue_unlock(s->all_processes); // Libera lista global
                queue_enqueue(s->ready_queue, arrived);               // Ingresa el proceso a la cola LISTOS
            }
        }

        pthread_mutex_lock(&s->speed_mutex);   // Bloquea velocidad configurada
        int ms = s->ms_per_tick;               // Lee ms reales por tick
        pthread_mutex_unlock(&s->speed_mutex); // Libera mutex de velocidad

        pthread_mutex_lock(&s->policy_mutex);  // Bloquea configuracion del planificador
        SchedulerPolicy policy = s->policy;    // Lee politica activa (RR o SRTF)
        int quantum = s->quantum;              // Lee quantum vigente para RR
        pthread_mutex_unlock(&s->policy_mutex); // Libera mutex de politica

        // Selecciona el proceso a ejecutar en este tick segun RR o SRTF
        Process* next;
        if (policy == POLICY_RR) {             // Si la politica activa es Round Robin
            next = rr_select(s->ready_queue, running, &ticks_on_cpu, quantum); // Seleccion RR
        } else {                               // Si la politica activa es SRTF
            next = srtf_select(s->ready_queue, running); // Seleccion SRTF con desapropiacion
            if (next != running) {             // Si hubo cambio de contexto en SRTF
                ticks_on_cpu = 0;              // Reinicia contador de ticks en CPU
            }
        }
        running = next;                        // Asigna el proceso elegido a la CPU

        // Registra estado RUNNING y tiempo de respuesta si es la primera vez que corre
        int active_pid = -1;                   // PID del proceso activo para consultar la MMU
        int ref_index  = -1;                   // Indice en la secuencia de referencias del proceso
        if (running != NULL) {
            if (s->all_processes) queue_lock(s->all_processes); // Bloquea lista global para actualizar PCB
            running->state = PROCESS_STATE_RUNNING;             // Marca estado actual como RUNNING
            if (running->first_run_time < 0) {                  // Si es la primera ejecucion en CPU
                running->first_run_time = tick;                 // Guarda tick de primer despacho
                running->response_time  = tick - running->arrival_time; // Calcula Response Time
            }
            active_pid = running->pid;                          // Guarda PID para la MMU fuera del lock
            ref_index  = running->burst_time - running->remaining_time; // Indice = ejecutado hasta ahora
            if (s->all_processes) queue_unlock(s->all_processes); // Libera lista global antes de llamar MMU
        }

        pthread_mutex_lock(&s->current_mutex); // Bloquea puntero current_process
        s->current_process = running;          // Publica el proceso en ejecucion para la CLI ('ps')
        pthread_mutex_unlock(&s->current_mutex); // Libera current_mutex

        // MODULO 14: Ejecucion sincrona de la MMU antes de consumir la rafaga de CPU
        if (running != NULL && s->mmu != NULL) { // Si hay un proceso ejecutandose y MMU configurada
            mmu_access_page(s->mmu, active_pid, ref_index, tick); // Resuelve Hit/Fault/Reemplazo
        }

        gantt_record_tick(&s->gantt_tracker, tick, running); // Registra el tick en el Diagrama de Gantt

        // Actualiza waiting_time de procesos en READY y consume 1 tick del proceso en CPU
        Process* completed_proc = NULL; // Guarda referencia si el proceso termina en este tick
        int completed_tick = 0;         // Guarda el tick de finalizacion
        int completed_pid  = -1;        // Guarda el PID para liberar sus marcos en la MMU

        if (s->all_processes) {
            queue_lock(s->all_processes);      // Bloquea lista global mientras actualiza PCBs
            QueueNode* node = s->all_processes->head; // Inicia recorrido de todos los procesos
            while (node) {
                Process* p = node->proc;       // Obtiene el PCB del nodo actual
                if (p && p != running && p->state == PROCESS_STATE_READY) { // Si espera en READY
                    p->waiting_time++;         // Suma 1 tick de espera acumulado
                }
                node = node->next;             // Avanza al siguiente proceso
            }
        }

        if (running != NULL) {                 // Si la CPU no estuvo ociosa en este tick
            running->remaining_time--;         // Consume 1 tick de la rafaga restante
            ticks_on_cpu++;                    // Suma 1 tick continuo en CPU

            if (running->remaining_time <= 0) { // Si el proceso completo toda su rafaga
                running->remaining_time  = 0;   // Asegura restante exacto en 0
                running->state           = PROCESS_STATE_TERMINATED; // Pasa a estado TERMINATED
                running->completion_time = tick + 1;                 // Tick de finalizacion
                running->turnaround_time = running->completion_time - running->arrival_time; // TAT
                running->waiting_time    = running->turnaround_time - running->burst_time;   // WT
                if (running->waiting_time < 0) running->waiting_time = 0; // Protege contra negativo

                completed_proc = running;      // Guarda puntero para notificar callback fuera del lock
                completed_tick = running->completion_time; // Guarda tick final
                completed_pid  = running->pid; // Guarda PID para liberar marcos fisicos en MMU
                running        = NULL;         // Libera la CPU para el siguiente tick
                ticks_on_cpu   = 0;            // Reinicia contador de CPU
            }
        }

        if (s->all_processes) {
            queue_unlock(s->all_processes);    // Libera el mutex de all_processes
        }

        // MODULO 14: Libera inmediatamente los marcos fisicos de RAM cuando el proceso termina
        if (completed_pid > 0 && s->mmu != NULL) {
            mmu_release_process_frames(s->mmu, completed_pid); // Pasa sus marcos a estado FREE
        }

        if (completed_proc && s->on_process_complete) { // Si hay callback registrado
            s->on_process_complete(completed_proc, completed_tick); // Notifica finalizacion
        }

        pthread_mutex_lock(&s->current_mutex); // Bloquea current_mutex
        s->current_process = running;          // Actualiza proceso en CPU (NULL si ya termino)
        pthread_mutex_unlock(&s->current_mutex); // Libera current_mutex

        pthread_mutex_lock(&s->ctrl_mutex);    // Bloquea ctrl_mutex
        s->clock_ticks = tick + 1;             // Incrementa el reloj simulado en +1 tick
        pthread_mutex_unlock(&s->ctrl_mutex);  // Libera ctrl_mutex

        sleep_ms_interruptible(s, ms);         // Ejecuta el retardo visual configurado en set_speed
    }

    // Si el simulador se detuvo mientras un proceso estaba en CPU, lo devuelve a READY
    if (running != NULL) {
        if (s->all_processes) queue_lock(s->all_processes);   // Protege cambio de estado
        running->state = PROCESS_STATE_READY;                 // Marca como READY
        if (s->all_processes) queue_unlock(s->all_processes); // Libera all_processes
        queue_enqueue(s->ready_queue, running);               // Reencola en ready_queue
    }

    pthread_mutex_lock(&s->current_mutex); // Bloquea current_mutex
    s->current_process = NULL;             // Limpia referencia en CPU
    pthread_mutex_unlock(&s->current_mutex); // Libera current_mutex

    pthread_mutex_lock(&s->ctrl_mutex);    // Bloquea ctrl_mutex
    s->running = false;                    // Indica que el motor ya no esta ejecutandose
    pthread_mutex_unlock(&s->ctrl_mutex);  // Libera ctrl_mutex

    return NULL; // Termina el hilo motor limpiamente
}

// Inicializa el CpuScheduler vinculando colas de procesos y la MMU (Modulo 14)
void scheduler_init(CpuScheduler* scheduler,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes,
                    MMU* mmu,
                    void (*on_complete)(Process*, int)) {
    if (!scheduler) return; // Valida puntero nulo

    scheduler->clock_ticks         = 0;                   // Reloj inicia en tick 0
    scheduler->ms_per_tick         = DEFAULT_MS_PER_TICK; // 1000 ms por defecto
    scheduler->running             = false;               // Motor detenido inicialmente
    scheduler->paused              = false;               // Sin pausa inicial
    scheduler->stop_requested      = false;               // Sin peticion de salida
    scheduler->thread_started      = false;               // Hilo aun no lanzado
    scheduler->ready_queue         = ready_queue;         // Enlaza cola de listos
    scheduler->pending_queue       = pending_queue;       // Enlaza cola de llegadas futuras
    scheduler->all_processes       = all_processes;       // Enlaza registro global de procesos
    scheduler->mmu                 = mmu;                 // Enlaza subsistema de memoria (Modulo 14)
    scheduler->current_process     = NULL;                // CPU inicialmente libre
    scheduler->policy              = POLICY_RR;           // Planificador inicial: Round Robin
    scheduler->quantum             = DEFAULT_QUANTUM;     // Quantum por defecto: 2 ticks
    scheduler->on_process_complete = on_complete;         // Registra callback opcional

    gantt_init(&scheduler->gantt_tracker);                // Inicializa historial de Gantt

    pthread_mutex_init(&scheduler->speed_mutex,   NULL);  // Inicializa mutex de velocidad
    pthread_mutex_init(&scheduler->ctrl_mutex,    NULL);  // Inicializa mutex de control
    pthread_cond_init (&scheduler->ctrl_cond,     NULL);  // Inicializa condicion de pausa/reanudacion
    pthread_mutex_init(&scheduler->current_mutex, NULL);  // Inicializa mutex de proceso en CPU
    pthread_mutex_init(&scheduler->policy_mutex,  NULL);  // Inicializa mutex de politica
}

// Libera recursos internos del motor de scheduling
void scheduler_destroy(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero nulo

    gantt_destroy(&scheduler->gantt_tracker); // Libera registros del Diagrama de Gantt

    pthread_mutex_destroy(&scheduler->speed_mutex);   // Destruye mutex de velocidad
    pthread_mutex_destroy(&scheduler->ctrl_mutex);    // Destruye mutex de control
    pthread_cond_destroy (&scheduler->ctrl_cond);     // Destruye variable de condicion
    pthread_mutex_destroy(&scheduler->current_mutex); // Destruye mutex de proceso activo
    pthread_mutex_destroy(&scheduler->policy_mutex);  // Destruye mutex de politica
}

// Inicia el hilo motor o lo reanuda si ya estaba pausado
int scheduler_start(CpuScheduler* scheduler) {
    if (!scheduler) return -1; // Retorna error si scheduler es NULL

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control del motor

    if (scheduler->thread_started) { // Si el hilo ya habia sido lanzado antes
        if (scheduler->paused) {     // Si se encontraba en pausa
            scheduler->paused = false;              // Quita la bandera de pausa
            int tick = scheduler->clock_ticks;      // Lee el tick actual
            pthread_cond_signal(&scheduler->ctrl_cond); // Despierta al hilo motor
            pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera el mutex
            printf("[Scheduler] Motor reanudado en tick %d.\n", tick); // Informa reanudacion
        } else {                     // Si ya estaba corriendo activamente
            pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera el mutex
            printf("[Scheduler] El motor ya se encuentra en ejecucion.\n"); // Informa estado
        }
        return 0;                    // Retorna exito
    }

    scheduler->running        = true;  // Marca el motor como activo
    scheduler->paused         = false; // Sin pausa
    scheduler->stop_requested = false; // Sin detencion
    scheduler->clock_ticks    = 0;     // Inicia el reloj en tick 0

    int rc = pthread_create(&scheduler->thread, NULL, // Crea el hilo POSIX del motor
                            scheduler_thread_func, scheduler);
    if (rc != 0) {                     // Si fallo la creacion del hilo
        scheduler->running = false;    // Revierte bandera running
        pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera mutex
        perror("[Scheduler] Error al crear hilo");    // Reporta error
        return -1;                     // Retorna codigo de error
    }

    scheduler->thread_started = true;  // Marca que el hilo existe y esta activo
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera mutex de control

    pthread_mutex_lock(&scheduler->policy_mutex);   // Lee politica para mensaje informativo
    SchedulerPolicy policy = scheduler->policy;
    int quantum = scheduler->quantum;
    pthread_mutex_unlock(&scheduler->policy_mutex);

    pthread_mutex_lock(&scheduler->speed_mutex);    // Lee velocidad para mensaje informativo
    int ms = scheduler->ms_per_tick;
    pthread_mutex_unlock(&scheduler->speed_mutex);

    printf("[Scheduler] Motor iniciado. Politica: %s | Quantum: %d | Velocidad: %d ms/tick.\n",
           policy_to_string(policy), quantum, ms); // Imprime configuracion inicial
    return 0; // Exito
}

// Pausa temporalmente el reloj simulado del motor
void scheduler_pause(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    if (!scheduler->running) {                  // Si no esta iniciado
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        printf("[Scheduler] El motor no esta en ejecucion.\n");
        return;
    }
    if (scheduler->paused) {                    // Si ya estaba pausado
        int tick = scheduler->clock_ticks;
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        printf("[Scheduler] El motor ya esta pausado (tick %d).\n", tick);
        return;
    }
    scheduler->paused = true;                   // Activa bandera de pausa
    int tick = scheduler->clock_ticks;          // Lee tick actual
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control
    printf("[Scheduler] Motor pausado en tick %d.\n", tick); // Confirma pausa
}

// Reanuda el motor si se encontraba pausado
void scheduler_resume(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    if (scheduler->paused) {                    // Solo reanuda si estaba en pausa
        scheduler->paused = false;              // Desactiva pausa
        int tick = scheduler->clock_ticks;      // Lee tick actual
        pthread_cond_signal(&scheduler->ctrl_cond); // Despierta al hilo motor
        pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control
        printf("[Scheduler] Motor reanudado en tick %d.\n", tick);
        return;
    }
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control si no estaba pausado
}

// Solicita el cierre ordenado del hilo motor
void scheduler_stop(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    if (!scheduler->thread_started) {           // Si el hilo nunca arranco, no hace nada
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        return;
    }
    scheduler->stop_requested = true;           // Marca solicitud de detencion
    scheduler->paused         = false;          // Desbloquea en caso de estar pausado
    pthread_cond_signal(&scheduler->ctrl_cond); // Despierta el hilo para que salga
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control

    printf("[Scheduler] Solicitud de detencion enviada.\n");
}

// Espera a que el hilo del motor termine su ejecucion
void scheduler_join(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    bool started = scheduler->thread_started;   // Verifica si el hilo fue iniciado
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control
    if (!started) return;                       // Si no fue iniciado, retorna

    pthread_join(scheduler->thread, NULL);      // Espera terminacion del hilo POSIX

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    scheduler->thread_started = false;          // Marca el hilo como ya finalizado
    int ticks = scheduler->clock_ticks;         // Lee total de ticks ejecutados
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control

    printf("[Scheduler] Hilo del motor finalizado. Ticks totales: %d.\n", ticks);
}

// Ajusta el retardo real por tick (entre MIN_MS_PER_TICK y MAX_MS_PER_TICK)
void scheduler_set_speed(CpuScheduler* scheduler, int ms) {
    if (!scheduler) return; // Valida puntero

    if (ms < MIN_MS_PER_TICK) ms = MIN_MS_PER_TICK; // Limita cota inferior
    if (ms > MAX_MS_PER_TICK) ms = MAX_MS_PER_TICK; // Limita cota superior

    pthread_mutex_lock(&scheduler->speed_mutex);    // Bloquea velocidad
    scheduler->ms_per_tick = ms;                    // Actualiza milisegundos por tick
    pthread_mutex_unlock(&scheduler->speed_mutex);  // Libera velocidad

    printf("[Scheduler] Velocidad ajustada a %d ms/tick.\n", ms);
}

// Cambia en caliente el algoritmo de planificacion (RR o SRTF) y el quantum
void scheduler_set_policy(CpuScheduler* scheduler, SchedulerPolicy policy, int quantum) {
    if (!scheduler) return;                         // Valida puntero
    if (quantum < 1) quantum = DEFAULT_QUANTUM;     // Asegura quantum valido >= 1

    pthread_mutex_lock(&scheduler->policy_mutex);   // Bloquea politica
    scheduler->policy  = policy;                    // Actualiza algoritmo
    scheduler->quantum = quantum;                   // Actualiza quantum
    pthread_mutex_unlock(&scheduler->policy_mutex); // Libera politica

    if (policy == POLICY_RR) {                      // Imprime mensaje acorde a la politica
        printf("[Scheduler] Politica: %s | Quantum: %d tick(s).\n",
               policy_to_string(policy), quantum);
    } else {
        printf("[Scheduler] Politica: %s.\n", policy_to_string(policy));
    }
}

// Obtiene de forma segura la politica de planificacion actual
SchedulerPolicy scheduler_get_policy(CpuScheduler* scheduler) {
    if (!scheduler) return POLICY_RR; // Valor por defecto ante puntero nulo

    pthread_mutex_lock(&scheduler->policy_mutex); // Bloquea politica
    SchedulerPolicy p = scheduler->policy;        // Copia valor
    pthread_mutex_unlock(&scheduler->policy_mutex); // Libera politica
    return p;
}

// Obtiene de forma hilo-segura el tick actual de simulacion
int scheduler_get_tick(CpuScheduler* scheduler) {
    if (!scheduler) return -1; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Bloquea control
    int t = scheduler->clock_ticks;             // Lee reloj simulado
    pthread_mutex_unlock(&scheduler->ctrl_mutex); // Libera control
    return t;
}

// Obtiene de forma hilo-segura el proceso que esta usando la CPU
Process* scheduler_get_current(CpuScheduler* scheduler) {
    if (!scheduler) return NULL; // Valida puntero

    pthread_mutex_lock(&scheduler->current_mutex); // Bloquea current_mutex
    Process* p = scheduler->current_process;       // Copia puntero actual
    pthread_mutex_unlock(&scheduler->current_mutex); // Libera current_mutex
    return p;
}

// Imprime un resumen del estado actual del motor de planificacion
void scheduler_print_status(CpuScheduler* scheduler) {
    if (!scheduler) return; // Valida puntero

    pthread_mutex_lock(&scheduler->ctrl_mutex); // Lee flags de control y reloj
    bool running = scheduler->running;
    bool paused  = scheduler->paused;
    int  ticks   = scheduler->clock_ticks;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);

    pthread_mutex_lock(&scheduler->speed_mutex); // Lee velocidad actual
    int ms = scheduler->ms_per_tick;
    pthread_mutex_unlock(&scheduler->speed_mutex);

    pthread_mutex_lock(&scheduler->policy_mutex); // Lee politica y quantum
    SchedulerPolicy policy  = scheduler->policy;
    int             quantum = scheduler->quantum;
    pthread_mutex_unlock(&scheduler->policy_mutex);

    pthread_mutex_lock(&scheduler->current_mutex); // Lee proceso activo en CPU
    Process* cur = scheduler->current_process;
    pthread_mutex_unlock(&scheduler->current_mutex);

    printf("==================================================\n");
    printf("MOTOR DE SCHEDULING - ESTADO\n");
    printf("==================================================\n");
    printf("Estado         : %s\n",
           !running ? "DETENIDO" : (paused ? "PAUSADO" : "ACTIVO"));
    printf("Politica       : %s\n", policy_to_string(policy));
    printf("Quantum        : %d tick(s)\n", quantum);
    printf("Tick actual    : %d\n", ticks);
    printf("ms por tick    : %d ms\n", ms);
    printf("Cola de listos : %d proceso(s)\n", queue_size(scheduler->ready_queue));
    if (cur) {
        printf("En CPU         : PID %d (%s) - restante: %d tick(s)\n",
               cur->pid, cur->name, cur->remaining_time);
    } else {
        printf("En CPU         : [IDLE]\n");
    }
    printf("==================================================\n");
}
