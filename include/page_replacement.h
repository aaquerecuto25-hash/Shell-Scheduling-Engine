#ifndef PAGE_REPLACEMENT_H
#define PAGE_REPLACEMENT_H

// ============================================================================
// MODULO 13: Algoritmos de Reemplazo Local (FIFO y LRU)
// Issue #18 - Fase II: Deteccion de Hits/Faults, reemplazo e historial
// ============================================================================

#include "mmu.h"        // Incluye MMU, PageTable, PageFaultEvent y ReplacementPolicy
#include "page_table.h" // Incluye pt_find_by_pid_locked

// Ejecuta el acceso a la pagina logica ref_string[ref_index] del proceso pid en el tick actual.
// Detecta Page Hit / Page Fault y aplica reemplazo local FIFO o LRU si supera 3 marcos.
bool mmu_access_page(MMU* mmu, int pid, int ref_index, int current_tick);

// Selecciona la pagina victima residente usando FIFO (menor load_tick / load_seq)
int repl_select_victim_fifo(const PageTable* pt);

// Selecciona la pagina victima residente usando LRU (menor last_used_tick / load_seq)
int repl_select_victim_lru(const PageTable* pt);

// Imprime el historial cronologico de fallos, reemplazos y resumen (comando 'pagefaults')
void mmu_print_pagefaults(MMU* mmu);

#endif // PAGE_REPLACEMENT_H
