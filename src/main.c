// ============================================================================
// PUNTO DE ENTRADA PRINCIPAL - FASE I y FASE II (MODULO 11 + MODULO 14 + CLI)
// Inicializa las colas, la MMU, el Hilo Motor y ejecuta el Hilo CLI
// ============================================================================

#include "common.h"        // Incluye librerias estandar y pthread
#include "pcb.h"           // Incluye ciclo de vida del PCB
#include "process_queue.h" // Incluye colas hilo-seguras de procesos
#include "cpu_scheduler.h" // Incluye motor de planificacion (Modulo 4 + Modulo 14)
#include "mmu.h"           // Incluye subsistema de memoria paginada (Modulo 11)
#include "cli.h"           // Incluye interprete de comandos (Modulo 6 + Modulo 15)

// Callback opcional invocado cuando un proceso completa toda su rafaga
static void on_process_complete(Process* proc, int finish_tick) {
    (void)proc;        // El estado TERMINATED ya fue actualizado dentro del motor
    (void)finish_tick; // Se conserva la firma de callback para extensibilidad
}

int main(void) {
    srand((unsigned int)time(NULL)); // Inicializa semilla aleatoria para secuencias de paginas

    ProcessQueue ready_queue;   // Cola de procesos listos para CPU (READY)
    ProcessQueue pending_queue; // Cola de procesos por lotes pendientes segun arrival_time (NEW)
    ProcessQueue all_processes; // Registro maestro de todos los procesos creados

    queue_init(&ready_queue);   // Inicializa mutex y punteros de ready_queue
    queue_init(&pending_queue); // Inicializa mutex y punteros de pending_queue
    queue_init(&all_processes); // Inicializa mutex y punteros de all_processes

    MMU mmu;                    // Modulo 11: Instancia principal de la MMU (64 KB / 8 marcos)
    mmu_init(&mmu);             // Inicializa los 8 marcos en FREE y politica FIFO por defecto

    CpuScheduler scheduler;     // Instancia del Hilo Motor de Scheduling
    scheduler_init(&scheduler,  // Conecta colas, MMU (Modulo 14) y callback al motor
                   &ready_queue,
                   &pending_queue,
                   &all_processes,
                   &mmu,
                   on_process_complete);

    cli_run(&scheduler, &all_processes); // Ejecuta el Hilo CLI interactivo en el hilo principal

    scheduler_stop(&scheduler);          // Solicita detencion ordenada al hilo motor
    scheduler_join(&scheduler);          // Espera a que el hilo motor finalice por completo
    scheduler_destroy(&scheduler);       // Destruye mutexes, condicion y Gantt del motor

    mmu_destroy(&mmu);                   // Modulo 11/12/13: Libera tablas de paginas, logs y mutex MMU

    queue_destroy(&ready_queue);         // Libera nodos de ready_queue (sin destruir PCBs)
    queue_destroy(&pending_queue);       // Libera nodos de pending_queue (sin destruir PCBs)
    queue_destroy_with_processes(&all_processes); // Libera nodos y todos los PCBs una sola vez

    printf("[Main]: Sistema finalizado correctamente.\n"); // Confirma cierre limpio
    return 0; // Retorna codigo de salida exitoso
}
