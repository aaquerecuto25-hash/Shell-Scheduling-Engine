#ifndef BATCH_LOADER_H
#define BATCH_LOADER_H

// ============================================================================
// MODULO 7 (Fase I) + MODULO 15 (Fase II): Carga por Lotes Extendida (5 cols)
// Issue #20 - Parseo de NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB + registro MMU
// ============================================================================

#include "common.h"        // Incluye tipos estandar
#include "pcb.h"           // Incluye estructura Process
#include "process_queue.h" // Incluye colas de procesos
#include "mmu.h"           // Modulo 11: Estructura MMU
#include "page_table.h"    // Modulo 12: pt_register_process para inicializar tablas

// Lee un archivo de traza con formato de 5 columnas:
// # NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB
// Job_Alpha, 6, 1, 0, 40
// Retorna la cantidad de procesos cargados e inicializados en MMU, o -1 si hay error.
int batch_load_file(const char* filepath,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes_queue,
                    MMU* mmu,
                    int current_tick);

#endif // BATCH_LOADER_H
