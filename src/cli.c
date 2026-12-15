// ============================================================================
// MODULO 6 (Fase I) + MODULO 15 (Fase II): Interprete de Comandos (CLI)
// Issue #20 - Extension de create/load y comandos de memoria (set_repl, mem,
//             pagetable, pagefaults)
// ============================================================================

#include "cli.h"              // Incluye prototipo de cli_run y CpuScheduler
#include "pcb.h"              // Incluye estados y funciones de impresion del PCB
#include "batch_loader.h"     // Modulo 15: Carga por lotes de 5 columnas
#include "metrics_gantt.h"    // Modulo 8: Impresion de Gantt y estadisticas
#include "mmu.h"              // Modulo 11: Politica MMU y mapa fisico de RAM
#include "page_table.h"       // Modulo 12: Registro y consulta de Tablas de Paginas
#include "page_replacement.h" // Modulo 13: Historial de fallos y reemplazos

#define MAX_INPUT_LEN 256     // Tamano maximo de linea aceptada por consola
#define MAX_ARGS 16           // Cantidad maxima de tokens por comando

// Parsea una cadena de digitos como entero positivo estricto (> 0) evitando overflow
static bool parse_positive_int(const char* str, int* out) {
    if (!str || str[0] == '\0') return false;    // Rechaza nulo o cadena vacia
    for (int i = 0; str[i] != '\0'; i++) {       // Recorre cada caracter
        if (!isdigit((unsigned char)str[i])) return false; // Solo acepta digitos 0-9
    }
    errno = 0;                                   // Limpia errno antes de strtol
    long val = strtol(str, NULL, 10);            // Convierte en base 10
    if (errno == ERANGE || val <= 0 || val > INT_MAX) return false; // Valida rango > 0
    *out = (int)val;                             // Almacena el entero validado
    return true;                                 // Exito
}

// Imprime el manual de comandos de la Fase I y Fase II
static void print_help(void) {
    printf("\n==================================================================\n");
    printf("               COMANDOS DISPONIBLES EN LA CLI\n");
    printf("==================================================================\n");
    printf(" --- PLANIFICACION DE CPU (Fase I) ---\n");
    printf(" create <nombre> <burst> <tam_kb> [prioridad]\n");
    printf("   Crea un proceso, su PCB y su Tabla de Paginas en la MMU.\n");
    printf(" load <archivo>\n");
    printf("   Carga lote de 5 columnas: NOMBRE, BURST, PRIO, ARRIVAL, TAM_KB.\n");
    printf(" ps\n");
    printf("   Muestra la tabla con el estado de todos los procesos.\n");
    printf(" pcb <PID>\n");
    printf("   Muestra el detalle del PCB del proceso indicado.\n");
    printf(" set_sched <RR|SRTF> [quantum]\n");
    printf("   Cambia la politica de planificacion de CPU (en caliente).\n");
    printf(" set_speed <ms_por_tick>\n");
    printf("   Ajusta la velocidad del reloj discreto (50-5000 ms).\n");
    printf(" start / pause\n");
    printf("   Inicia/reanuda o pausa temporalmente el reloj simulado.\n");
    printf(" gantt / stats\n");
    printf("   Imprime el Diagrama de Gantt o las estadisticas globales.\n");
    printf(" --- GESTION DE MEMORIA PAGINADA / MMU (Fase II) ---\n");
    printf(" set_repl <FIFO|LRU>\n");
    printf("   Cambia la politica de reemplazo de paginas (defecto: FIFO).\n");
    printf(" mem\n");
    printf("   Muestra el mapa fisico actual de los 8 marcos de RAM (64 KB).\n");
    printf(" pagetable <PID>\n");
    printf("   Despliega la Tabla de Paginas y secuencia del proceso PID.\n");
    printf(" pagefaults\n");
    printf("   Muestra el historial cronologico de Hits/Faults/Reemplazos.\n");
    printf(" --- SISTEMA ---\n");
    printf(" help / exit\n");
    printf("   Muestra esta ayuda o detiene los hilos limpiamente para salir.\n");
    printf("==================================================================\n");
}

// Despliega la tabla de procesos del sistema (comando 'ps')
static void cmd_ps(ProcessQueue* all_procs, Process* current_proc) {
    printf("\nPID   NOMBRE           ESTADO        BURST RESTANTE   PRIORIDAD\n");
    printf("--------------------------------------------------------------\n");

    queue_lock(all_procs);                     // Bloquea la lista global para lectura segura
    QueueNode* node = all_procs->head;         // Toma el primer nodo
    if (!node) {                               // Si no hay procesos creados
        printf("[No hay procesos registrados en el sistema]\n");
    }

    while (node) {                             // Recorre todos los procesos registrados
        Process* curr = node->proc;            // Extrae el PCB del nodo actual
        if (curr) {
            const char* st = pcb_state_to_string(curr->state); // Convierte estado a texto
            if (current_proc && curr->pid == current_proc->pid && curr->state != PROCESS_STATE_TERMINATED) {
                st = "RUNNING";                // Asegura mostrar RUNNING si esta en CPU
            }
            char burst_buf[24];                // Buffer para alinear el tiempo restante
            snprintf(burst_buf, sizeof(burst_buf), "%ds", curr->remaining_time);
            printf("%-5d %-16s %-13s %-16s %d\n", // Imprime fila formateada
                   curr->pid, curr->name, st, burst_buf, curr->priority);
        }
        node = node->next;                     // Avanza al siguiente nodo
    }
    queue_unlock(all_procs);                   // Libera el mutex de all_processes
    printf("\n");
}

// Muestra el detalle completo del PCB de un proceso dado su PID (comando 'pcb')
static void cmd_pcb(ProcessQueue* all_procs, const char* pid_str) {
    int pid = 0;                               // Variable para almacenar el PID validado
    if (!parse_positive_int(pid_str, &pid)) {  // Valida que sea entero positivo
        printf("[ERROR DE TIPO]: El PID debe ser un numero entero positivo.\n");
        return;
    }

    queue_lock(all_procs);                     // Bloquea lista global
    Process* found = NULL;                     // Puntero al proceso buscado
    QueueNode* node = all_procs->head;         // Recorre desde el inicio
    while (node) {
        if (node->proc && node->proc->pid == pid) { // Coincidencia por PID
            found = node->proc;
            break;
        }
        node = node->next;
    }

    if (!found) {                              // Si el PID no existe
        queue_unlock(all_procs);               // Libera antes de retornar
        printf("[ERROR]: No existe ningun proceso con PID %d en el sistema.\n", pid);
        return;
    }

    pcb_print_details(found);                  // Imprime el detalle del PCB bajo el mutex
    queue_unlock(all_procs);                   // Libera lista global
}

// Bucle principal del Hilo CLI: lee, valida y despacha comandos del usuario
void cli_run(CpuScheduler* scheduler, ProcessQueue* all_processes) {
    char input[MAX_INPUT_LEN];                 // Buffer de entrada por teclado

    printf("\n==================================================================\n");
    printf("  SIMULADOR DE KERNEL Y MMU CLI - SISTEMAS OPERATIVOS UCAB (FASE II)\n");
    printf("  RAM: %d KB (%d Marcos de %d KB) | Cuota: %d marcos | Repl: %s\n",
           RAM_CAPACITY_KB, TOTAL_FRAMES, PAGE_SIZE_KB, MAX_RESIDENT_FRAMES,
           mmu_policy_to_string(mmu_get_policy(scheduler->mmu)));
    printf("  Escriba 'help' para ver la lista de comandos disponibles.\n");
    printf("==================================================================\n\n");

    while (1) {                                // Bucle interactivo hasta 'exit' o EOF
        printf("kernel-cli> ");                // Muestra el prompt
        fflush(stdout);                        // Fuerza impresion inmediata del prompt

        if (!fgets(input, sizeof(input), stdin)) { // Lee linea desde entrada estandar
            break;                             // Sale limpiamente ante EOF
        }

        size_t len = strlen(input);            // Verifica si la linea excedio el buffer
        if (len == sizeof(input) - 1 && input[len - 1] != '\n' && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) {} // Descarta resto de la linea
            printf("[ERROR DE SINTAXIS]: Linea demasiado larga (maximo %d caracteres).\n",
                   MAX_INPUT_LEN - 1);
            continue;
        }

        input[strcspn(input, "\r\n")] = '\0';  // Elimina salto de linea CR/LF

        char* args[MAX_ARGS];                  // Arreglo de punteros a argumentos
        int argc = 0;                          // Cantidad de tokens leidos
        char* token = strtok(input, " \t");    // Separa por espacios o tabulaciones
        while (token && argc < MAX_ARGS) {     // Almacena cada token hasta MAX_ARGS
            args[argc++] = token;
            token = strtok(NULL, " \t");
        }
        if (token != NULL) {                   // Rechaza si hubo demasiados argumentos
            printf("[ERROR DE SINTAXIS]: Demasiados argumentos en el comando.\n");
            continue;
        }

        if (argc == 0) {                       // Ignora lineas vacias
            continue;
        }

        const char* cmd = args[0];             // Primer token es el nombre del comando

        if (strcmp(cmd, "exit") == 0) {        // Comando 'exit'
            if (argc > 1) {
                printf("[ERROR]: El comando 'exit' no requiere argumentos.\n");
                continue;
            }
            printf("[CLI]: Deteniendo el sistema de forma limpia...\n");
            break;
        } else if (strcmp(cmd, "help") == 0) { // Comando 'help'
            if (argc > 1) {
                printf("[ERROR]: El comando 'help' no requiere argumentos.\n");
                continue;
            }
            print_help();
        } else if (strcmp(cmd, "start") == 0) { // Comando 'start'
            if (argc > 1) {
                printf("[ERROR]: El comando 'start' no requiere argumentos.\n");
                continue;
            }
            scheduler_start(scheduler);
        } else if (strcmp(cmd, "pause") == 0) { // Comando 'pause'
            if (argc > 1) {
                printf("[ERROR]: El comando 'pause' no requiere argumentos.\n");
                continue;
            }
            scheduler_pause(scheduler);
        } else if (strcmp(cmd, "ps") == 0) {    // Comando 'ps'
            if (argc > 1) {
                printf("[ERROR]: El comando 'ps' no requiere argumentos adicionales.\n");
                continue;
            }
            cmd_ps(all_processes, scheduler_get_current(scheduler));
        } else if (strcmp(cmd, "pcb") == 0) {   // Comando 'pcb <PID>'
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: pcb <PID>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: pcb <PID>\n");
                continue;
            }
            cmd_pcb(all_processes, args[1]);
        } else if (strcmp(cmd, "create") == 0) { // MODULO 15: create <nombre> <burst> <tam_kb> [prioridad]
            if (argc < 4) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: create <nombre> <burst> <tam_kb> [prioridad]\n");
                continue;
            }
            if (argc > 5) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: create <nombre> <burst> <tam_kb> [prioridad]\n");
                continue;
            }

            const char* name = args[1];        // Nombre del proceso sin espacios
            if (strlen(name) >= MAX_NAME_LEN) {
                printf("[ERROR DE PARAMETRO]: El nombre del proceso excede los %d caracteres.\n",
                       MAX_NAME_LEN - 1);
                continue;
            }

            int burst = 0;                     // Rafaga de CPU (> 0)
            if (!parse_positive_int(args[2], &burst)) {
                printf("[ERROR DE TIPO]: La rafaga (burst) debe ser un entero positivo mayor a 0.\n");
                continue;
            }

            int tam_kb = 0;                    // Modulo 15: Tamano del proceso en KB (> 0)
            if (!parse_positive_int(args[3], &tam_kb)) {
                printf("[ERROR DE TIPO]: El tamano en KB (tam_kb) debe ser un entero positivo mayor a 0.\n");
                continue;
            }

            int priority = DEFAULT_PRIORITY;   // Prioridad opcional (por defecto 3)
            if (argc == 5) {
                if (!parse_positive_int(args[4], &priority) ||
                    priority < MIN_PRIORITY || priority > MAX_PRIORITY) {
                    printf("[ERROR DE PARAMETRO]: La prioridad debe ser un entero entre %d y %d.\n",
                           MIN_PRIORITY, MAX_PRIORITY);
                    continue;
                }
            }

            int arrival = scheduler_get_tick(scheduler); // Toma el tick actual como llegada
            Process* proc = pcb_create(name, burst, priority, arrival); // Crea el PCB
            if (!proc) {
                printf("[ERROR]: No se pudo crear el PCB del proceso.\n");
                continue;
            }

            // MODULO 12/15: Registra Tabla de Paginas y secuencia de referencias ANTES de encolar
            if (!pt_register_process(scheduler->mmu, proc->pid, proc->name, tam_kb, proc->burst_time)) {
                pcb_destroy(proc);             // Limpia el PCB si fallo la reserva en la MMU
                printf("[ERROR]: No se pudo inicializar la tabla de paginas en la MMU.\n");
                continue;
            }

            proc->state = PROCESS_STATE_READY;          // Marca el proceso como READY
            queue_enqueue(all_processes, proc);         // Agrega al registro global
            queue_enqueue(scheduler->ready_queue, proc); // Encola en listos para planificacion

            int total_pages = (tam_kb + PAGE_SIZE_KB - 1) / PAGE_SIZE_KB; // Paginas calculadas
            printf("[OK]: Proceso '%s' creado (PID: %d | Burst: %d | Tamano: %d KB (%d paginas) | Prioridad: %d | Llegada: tick %d).\n",
                   proc->name, proc->pid, proc->burst_time, tam_kb, total_pages, proc->priority, proc->arrival_time);
        } else if (strcmp(cmd, "load") == 0) { // MODULO 15: load <archivo> (formato de 5 columnas)
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Falta ruta del archivo.\nUso correcto: load <ruta_archivo>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: load <ruta_archivo>\n");
                continue;
            }
            batch_load_file(args[1],
                            scheduler->ready_queue,
                            scheduler->pending_queue,
                            all_processes,
                            scheduler->mmu,
                            scheduler_get_tick(scheduler));
        } else if (strcmp(cmd, "set_sched") == 0) { // Comando 'set_sched <RR|SRTF> [quantum]'
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: set_sched <RR|SRTF> [quantum]\n");
                continue;
            }
            if (argc > 3) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: set_sched <RR|SRTF> [quantum]\n");
                continue;
            }

            SchedulerPolicy pol;               // Politica de CPU seleccionada
            if (strcmp(args[1], "RR") == 0) {
                pol = POLICY_RR;
            } else if (strcmp(args[1], "SRTF") == 0) {
                pol = POLICY_SRTF;
            } else {
                printf("[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos validos: RR, SRTF.\n");
                continue;
            }

            if (pol == POLICY_SRTF && argc == 3) { // SRTF no lleva quantum
                printf("[ERROR DE SINTAXIS]: El algoritmo SRTF no utiliza quantum.\nUso correcto: set_sched SRTF\n");
                continue;
            }

            int quantum = DEFAULT_QUANTUM;     // Quantum por defecto = 2
            if (argc == 3) {
                if (!parse_positive_int(args[2], &quantum)) {
                    printf("[ERROR DE PARAMETRO]: El quantum debe ser un numero entero positivo.\n");
                    continue;
                }
            }
            scheduler_set_policy(scheduler, pol, quantum);
        } else if (strcmp(cmd, "set_speed") == 0) { // Comando 'set_speed <ms_por_tick>'
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Falta el parametro de milisegundos.\nUso correcto: set_speed <ms_por_tick>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: set_speed <ms_por_tick>\n");
                continue;
            }
            int ms = 0;
            if (!parse_positive_int(args[1], &ms) || ms < MIN_MS_PER_TICK || ms > MAX_MS_PER_TICK) {
                printf("[ERROR DE PARAMETRO]: Velocidad invalida (%s). Debe ser un entero entre %d y %d ms.\n",
                       args[1], MIN_MS_PER_TICK, MAX_MS_PER_TICK);
                continue;
            }
            scheduler_set_speed(scheduler, ms);
        } else if (strcmp(cmd, "set_repl") == 0) { // MODULO 15: set_repl <FIFO|LRU>
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: set_repl <FIFO|LRU>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: set_repl <FIFO|LRU>\n");
                continue;
            }

            if (strcmp(args[1], "FIFO") == 0) {
                mmu_set_policy(scheduler->mmu, REPL_FIFO);
            } else if (strcmp(args[1], "LRU") == 0) {
                mmu_set_policy(scheduler->mmu, REPL_LRU);
            } else {
                printf("[ERROR DE PARAMETRO]: Algoritmo de reemplazo no reconocido. Validos: FIFO, LRU.\n");
            }
        } else if (strcmp(cmd, "mem") == 0) {   // MODULO 15: mem (Mapa de Memoria Fisica)
            if (argc > 1) {
                printf("[ERROR]: El comando 'mem' no requiere argumentos.\n");
                continue;
            }
            mmu_print_ram(scheduler->mmu);
        } else if (strcmp(cmd, "pagetable") == 0) { // MODULO 15: pagetable <PID>
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: pagetable <PID>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: pagetable <PID>\n");
                continue;
            }
            int pid = 0;
            if (!parse_positive_int(args[1], &pid)) {
                printf("[ERROR DE TIPO]: El PID debe ser un numero entero positivo.\n");
                continue;
            }
            pt_print(scheduler->mmu, pid);
        } else if (strcmp(cmd, "pagefaults") == 0) { // MODULO 15: pagefaults
            if (argc > 1) {
                printf("[ERROR]: El comando 'pagefaults' no requiere argumentos.\n");
                continue;
            }
            mmu_print_pagefaults(scheduler->mmu);
        } else if (strcmp(cmd, "gantt") == 0) { // Comando 'gantt'
            if (argc > 1) {
                printf("[ERROR]: El comando 'gantt' no requiere argumentos.\n");
                continue;
            }
            gantt_print(&scheduler->gantt_tracker, scheduler_get_tick(scheduler));
        } else if (strcmp(cmd, "stats") == 0) { // Comando 'stats'
            if (argc > 1) {
                printf("[ERROR]: El comando 'stats' no requiere argumentos.\n");
                continue;
            }
            stats_print(all_processes, &scheduler->gantt_tracker, scheduler_get_tick(scheduler));
        } else {                               // Comando desconocido
            printf("[ERROR]: Comando '%s' no reconocido. Escriba 'help' para ver la lista de comandos validos.\n",
                   cmd);
        }
    }
}
