#ifndef PAGE_TABLE_H
#define PAGE_TABLE_H

// ============================================================================
// MODULO 12: Gestion de Tablas de Paginas y Secuencia de Referencias
// Issue #17 - Fase II: Mapeo PID -> PageTable, paginas logicas y ref_string
// ============================================================================

#include "mmu.h" // Incluye las definiciones de MMU, PageTable y PageTableEntry

// Registra un nuevo proceso en la MMU creando su Tabla de Paginas y su ref_string aleatoria
bool pt_register_process(MMU* mmu, int pid, const char* name, int tam_kb, int burst_time);

// Busca la Tabla de Paginas asociada a un PID (asume mmu->mutex ya adquirido)
PageTable* pt_find_by_pid_locked(MMU* mmu, int pid);

// Verifica de forma hilo-segura si existe una Tabla de Paginas para el PID dado
bool pt_exists(MMU* mmu, int pid);

// Despliega la Tabla de Paginas y secuencia de referencias de un PID (comando 'pagetable')
void pt_print(MMU* mmu, int pid);

// Libera todas las Tablas de Paginas registradas en la MMU (asume mmu->mutex ya adquirido)
void pt_destroy_all(MMU* mmu);

#endif // PAGE_TABLE_H
