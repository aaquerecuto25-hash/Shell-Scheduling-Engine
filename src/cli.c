#include "cli.h"
#include "pcb.h"
#include "batch_loader.h"
#include "metrics_gantt.h"

#define MAX_INPUT_LEN 256
#define MAX_ARGS 16

static bool parse_positive_int(const char* str, int* out) {
    if (!str || str[0] == '\0') return false;
    for (int i = 0; str[i] != '\0'; i++) {
        if (!isdigit((unsigned char)str[i])) return false;
    }
    errno = 0;
    long val = strtol(str, NULL, 10);
    if (errno == ERANGE || val <= 0 || val > INT_MAX) return false;
    *out = (int)val;
    return true;
}

static void print_help(void) {
    printf("\n==================================================\n");
    printf("         COMANDOS DISPONIBLES EN LA CLI\n");
    printf("==================================================\n");
    printf(" create <nombre> <burst> [prioridad]\n");
    printf("   Crea un nuevo proceso y lo ingresa a LISTOS.\n");
    printf(" load <archivo>\n");
    printf("   Carga masiva de procesos desde un archivo de lote.\n");
    printf(" ps\n");
    printf("   Muestra la tabla con el estado de todos los procesos.\n");
    printf(" pcb <PID>\n");
    printf("   Muestra el detalle del PCB del proceso indicado.\n");
    printf(" set_sched <RR|SRTF> [quantum]\n");
    printf("   Cambia la politica de planificacion (en caliente).\n");
    printf(" set_speed <ms_por_tick>\n");
    printf("   Ajusta la velocidad del reloj discreto (50-5000 ms).\n");
    printf(" start\n");
    printf("   Inicia o reanuda la simulacion del procesador.\n");
    printf(" pause\n");
    printf("   Pausa temporalmente el avance del reloj de CPU.\n");
    printf(" gantt\n");
    printf("   Imprime el Diagrama de Gantt acumulado hasta ahora.\n");
    printf(" stats\n");
    printf("   Muestra las estadisticas globales de ejecucion.\n");
    printf(" help\n");
    printf("   Muestra esta lista de comandos disponibles.\n");
    printf(" exit\n");
    printf("   Detiene los hilos limpiamente y sale del programa.\n");
    printf("==================================================\n");
}

static void cmd_ps(ProcessQueue* all_procs, Process* current_proc) {
    printf("\nPID   NOMBRE           ESTADO        BURST RESTANTE   PRIORIDAD\n");
    printf("--------------------------------------------------------------\n");

    queue_lock(all_procs);
    QueueNode* node = all_procs->head;
    if (!node) {
        printf("[No hay procesos registrados en el sistema]\n");
    }

    while (node) {
        Process* curr = node->proc;
        if (curr) {
            const char* st = pcb_state_to_string(curr->state);
            if (current_proc && curr->pid == current_proc->pid && curr->state != PROCESS_STATE_TERMINATED) {
                st = "RUNNING";
            }
            char burst_buf[24];
            snprintf(burst_buf, sizeof(burst_buf), "%ds", curr->remaining_time);
            printf("%-5d %-16s %-13s %-16s %d\n",
                   curr->pid, curr->name, st, burst_buf, curr->priority);
        }
        node = node->next;
    }
    queue_unlock(all_procs);
    printf("\n");
}

static void cmd_pcb(ProcessQueue* all_procs, const char* pid_str) {
    int pid = 0;
    if (!parse_positive_int(pid_str, &pid)) {
        printf("[ERROR DE TIPO]: El PID debe ser un numero entero positivo.\n");
        return;
    }

    queue_lock(all_procs);
    Process* found = NULL;
    QueueNode* node = all_procs->head;
    while (node) {
        if (node->proc && node->proc->pid == pid) {
            found = node->proc;
            break;
        }
        node = node->next;
    }

    if (!found) {
        queue_unlock(all_procs);
        printf("[ERROR]: No existe ningun proceso con PID %d en el sistema.\n", pid);
        return;
    }

    pcb_print_details(found);
    queue_unlock(all_procs);
}

void cli_run(CpuScheduler* scheduler, ProcessQueue* all_processes) {
    char input[MAX_INPUT_LEN];
    printf("\n==================================================================\n");
    printf("  SIMULADOR DE KERNEL Y SCHEDULER CLI - SISTEMAS OPERATIVOS UCAB\n");
    printf("  Escriba 'help' para ver la lista de comandos disponibles.\n");
    printf("==================================================================\n\n");

    while (1) {
        printf("kernel-cli> ");
        fflush(stdout);

        if (!fgets(input, sizeof(input), stdin)) {
            break;
        }

        size_t len = strlen(input);
        if (len == sizeof(input) - 1 && input[len - 1] != '\n' && !feof(stdin)) {
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) {}
            printf("[ERROR DE SINTAXIS]: Linea demasiado larga (maximo %d caracteres).\n", MAX_INPUT_LEN - 1);
            continue;
        }

        input[strcspn(input, "\r\n")] = '\0';

        char* args[MAX_ARGS];
        int argc = 0;
        char* token = strtok(input, " \t");
        while (token && argc < MAX_ARGS) {
            args[argc++] = token;
            token = strtok(NULL, " \t");
        }
        if (token != NULL) {
            printf("[ERROR DE SINTAXIS]: Demasiados argumentos en el comando.\n");
            continue;
        }

        if (argc == 0) {
            continue;
        }

        const char* cmd = args[0];

        if (strcmp(cmd, "exit") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'exit' no requiere argumentos.\n");
                continue;
            }
            printf("[CLI]: Deteniendo el sistema de forma limpia...\n");
            break;
        } else if (strcmp(cmd, "help") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'help' no requiere argumentos.\n");
                continue;
            }
            print_help();
        } else if (strcmp(cmd, "start") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'start' no requiere argumentos.\n");
                continue;
            }
            scheduler_start(scheduler);
        } else if (strcmp(cmd, "pause") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'pause' no requiere argumentos.\n");
                continue;
            }
            scheduler_pause(scheduler);
        } else if (strcmp(cmd, "ps") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'ps' no requiere argumentos adicionales.\n");
                continue;
            }
            cmd_ps(all_processes, scheduler_get_current(scheduler));
        } else if (strcmp(cmd, "pcb") == 0) {
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: pcb <PID>\n");
                continue;
            }
            if (argc > 2) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: pcb <PID>\n");
                continue;
            }
            cmd_pcb(all_processes, args[1]);
        } else if (strcmp(cmd, "create") == 0) {
            if (argc < 3) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: create <nombre> <burst_time> [prioridad]\n");
                continue;
            }
            if (argc > 4) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: create <nombre> <burst_time> [prioridad]\n");
                continue;
            }

            const char* name = args[1];
            if (strlen(name) >= MAX_NAME_LEN) {
                printf("[ERROR DE PARAMETRO]: El nombre del proceso excede los %d caracteres.\n", MAX_NAME_LEN - 1);
                continue;
            }

            int burst = 0;
            if (!parse_positive_int(args[2], &burst)) {
                printf("[ERROR DE TIPO]: La rafaga (burst) debe ser un entero positivo mayor a 0.\n");
                continue;
            }

            int priority = DEFAULT_PRIORITY;
            if (argc == 4) {
                if (!parse_positive_int(args[3], &priority) ||
                    priority < MIN_PRIORITY || priority > MAX_PRIORITY) {
                    printf("[ERROR DE PARAMETRO]: La prioridad debe ser un entero entre %d y %d.\n",
                           MIN_PRIORITY, MAX_PRIORITY);
                    continue;
                }
            }

            int arrival = scheduler_get_tick(scheduler);
            Process* proc = pcb_create(name, burst, priority, arrival);
            if (proc) {
                proc->state = PROCESS_STATE_READY;
                queue_enqueue(all_processes, proc);
                queue_enqueue(scheduler->ready_queue, proc);
                printf("[OK]: Proceso '%s' creado con PID %d (Burst: %d, Prioridad: %d, Llegada: tick %d) e ingresado a LISTOS.\n",
                       proc->name, proc->pid, proc->burst_time, proc->priority, proc->arrival_time);
            }
        } else if (strcmp(cmd, "load") == 0) {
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
                            scheduler_get_tick(scheduler));
        } else if (strcmp(cmd, "set_sched") == 0) {
            if (argc < 2) {
                printf("[ERROR DE SINTAXIS]: Parametros insuficientes.\nUso correcto: set_sched <RR|SRTF> [quantum]\n");
                continue;
            }
            if (argc > 3) {
                printf("[ERROR DE SINTAXIS]: Demasiados parametros.\nUso correcto: set_sched <RR|SRTF> [quantum]\n");
                continue;
            }

            SchedulerPolicy pol;
            if (strcmp(args[1], "RR") == 0) {
                pol = POLICY_RR;
            } else if (strcmp(args[1], "SRTF") == 0) {
                pol = POLICY_SRTF;
            } else {
                printf("[ERROR DE PARAMETRO]: Algoritmo no reconocido. Algoritmos validos: RR, SRTF.\n");
                continue;
            }

            if (pol == POLICY_SRTF && argc == 3) {
                printf("[ERROR DE SINTAXIS]: El algoritmo SRTF no utiliza quantum.\nUso correcto: set_sched SRTF\n");
                continue;
            }

            int quantum = DEFAULT_QUANTUM;
            if (argc == 3) {
                if (!parse_positive_int(args[2], &quantum)) {
                    printf("[ERROR DE PARAMETRO]: El quantum debe ser un numero entero positivo.\n");
                    continue;
                }
            }
            scheduler_set_policy(scheduler, pol, quantum);
        } else if (strcmp(cmd, "set_speed") == 0) {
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
        } else if (strcmp(cmd, "gantt") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'gantt' no requiere argumentos.\n");
                continue;
            }
            gantt_print(&scheduler->gantt_tracker, scheduler_get_tick(scheduler));
        } else if (strcmp(cmd, "stats") == 0) {
            if (argc > 1) {
                printf("[ERROR]: El comando 'stats' no requiere argumentos.\n");
                continue;
            }
            stats_print(all_processes, &scheduler->gantt_tracker, scheduler_get_tick(scheduler));
        } else {
            printf("[ERROR]: Comando '%s' no reconocido. Escriba 'help' para ver la lista de comandos validos.\n", cmd);
        }
    }
}
