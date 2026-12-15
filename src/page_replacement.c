// ============================================================================
// MODULO 13: Algoritmos de Reemplazo Local (FIFO y LRU)
// Issue #18 - Implementacion de paginacion bajo demanda, victimas y log
// ============================================================================

#include "page_replacement.h" // Incluye prototipos del Modulo 13

// Busca el primer marco fisico FREE dentro de la RAM global (con mmu->mutex adquirido)
static int find_free_frame_locked(const MMU* mmu) {
    for (int i = 0; i < TOTAL_FRAMES; i++) { // Recorre los 8 marcos de RAM (0..7)
        if (!mmu->frames[i].occupied) {      // Verifica si el marco esta disponible
            return i;                        // Retorna el indice del primer marco libre
        }
    }
    return -1; // Retorna -1 si los 8 marcos de la RAM estan ocupados
}

// Registra un evento de acceso (Hit, Fault o Reemplazo) al final del historial (con mutex tomado)
static void append_fault_event_locked(MMU* mmu,
                                      int tick,
                                      const PageTable* pt,
                                      int page_num,
                                      bool is_hit,
                                      int frame_id,
                                      bool had_replacement,
                                      int victim_page,
                                      int victim_frame) {
    PageFaultEvent* ev = (PageFaultEvent*)malloc(sizeof(PageFaultEvent)); // Reserva nodo del historial
    if (!ev) return; // Si falla la memoria dinamica, omite el registro sin abortar la simulacion

    ev->tick            = tick;                // Guarda el tick en que ocurrio el acceso
    ev->pid             = pt->pid;             // Guarda el PID del proceso solicitante
    strncpy(ev->process_name, pt->process_name, MAX_NAME_LEN - 1); // Copia el nombre del proceso
    ev->process_name[MAX_NAME_LEN - 1] = '\0'; // Asegura terminador nulo
    ev->page_num        = page_num;            // Guarda la pagina logica solicitada
    ev->is_hit          = is_hit;              // Indica si fue acierto (true) o fallo (false)
    ev->frame_id        = frame_id;            // Guarda el marco fisico donde quedo la pagina
    ev->had_replacement = had_replacement;     // Indica si hubo expulsion de pagina victima
    ev->victim_page     = victim_page;         // Pagina expulsada (-1 si no hubo reemplazo)
    ev->victim_frame    = victim_frame;        // Marco reutilizado (-1 si no hubo reemplazo)
    ev->policy_used     = mmu->policy;         // Politica de reemplazo vigente en ese tick
    ev->next            = NULL;                // El nuevo evento sera el ultimo de la lista

    if (!mmu->fault_log_head) {                // Si el historial estaba vacio
        mmu->fault_log_head = ev;              // El evento es cabeza y cola a la vez
        mmu->fault_log_tail = ev;
    } else {                                   // Si ya habia eventos registrados
        mmu->fault_log_tail->next = ev;        // Enlaza al final de la lista
        mmu->fault_log_tail = ev;              // Actualiza el puntero cola
    }
}

// Selecciona la victima local con politica FIFO: pagina residente cargada hace mas tiempo
int repl_select_victim_fifo(const PageTable* pt) {
    if (!pt || !pt->entries) return -1; // Verifica que la tabla sea valida

    int victim = -1; // Indice de la pagina victima seleccionada (-1 si no hay residentes)
    for (int i = 0; i < pt->total_pages; i++) { // Recorre todas las paginas de la tabla
        const PageTableEntry* e = &pt->entries[i]; // Obtiene puntero a la entrada actual
        if (e->present != 1) continue;             // Solo considera paginas presentes en RAM

        if (victim == -1) {                        // Primera pagina residente encontrada
            victim = i;                            // Toma esta pagina como candidata inicial
        } else {                                   // Compara contra la mejor candidata actual
            const PageTableEntry* best = &pt->entries[victim]; // Entrada candidata actual
            if (e->load_tick < best->load_tick ||              // Menor tick de carga gana (mas antigua)
                (e->load_tick == best->load_tick && e->load_seq < best->load_seq)) { // Desempate FIFO
                victim = i;                        // Actualiza la pagina victima
            }
        }
    }
    return victim; // Retorna la pagina logica que debe ser expulsada
}

// Selecciona la victima local con politica LRU: pagina residente cuyo ultimo uso sea el mas antiguo
int repl_select_victim_lru(const PageTable* pt) {
    if (!pt || !pt->entries) return -1; // Verifica que la tabla sea valida

    int victim = -1; // Indice de la pagina victima seleccionada
    for (int i = 0; i < pt->total_pages; i++) { // Recorre todas las paginas de la tabla
        const PageTableEntry* e = &pt->entries[i]; // Obtiene puntero a la entrada actual
        if (e->present != 1) continue;             // Solo considera paginas presentes en RAM

        if (victim == -1) {                        // Primera pagina residente encontrada
            victim = i;                            // La selecciona como candidata inicial
        } else {                                   // Compara antiguedad de ultimo acceso
            const PageTableEntry* best = &pt->entries[victim]; // Candidata actual
            if (e->last_used_tick < best->last_used_tick ||    // Menor tick de ultimo uso es menos reciente
                (e->last_used_tick == best->last_used_tick && e->load_seq < best->load_seq)) { // Desempate
                victim = i;                        // Actualiza la pagina victima
            }
        }
    }
    return victim; // Retorna la pagina logica menos recientemente usada
}

// Resuelve de forma sincrona el acceso a memoria de un proceso durante un tick de CPU
bool mmu_access_page(MMU* mmu, int pid, int ref_index, int current_tick) {
    if (!mmu || pid <= 0 || ref_index < 0) return false; // Valida los argumentos de entrada

    pthread_mutex_lock(&mmu->mutex); // Bloquea la MMU para operar atomicamente sobre RAM y tablas

    PageTable* pt = pt_find_by_pid_locked(mmu, pid); // Busca la Tabla de Paginas del PID activo
    if (!pt || ref_index >= pt->ref_length) {        // Verifica que exista la tabla y el indice sea valido
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex antes de salir
        return false;                                // Retorna falso si no hay referencia valida
    }

    int page = pt->ref_string[ref_index];            // Obtiene la pagina logica referenciada en este tick
    if (page < 0 || page >= pt->total_pages) {       // Valida rango de la pagina solicitada
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex
        return false;                                // Retorna falso si el indice de pagina es invalido
    }

    PageTableEntry* entry = &pt->entries[page];      // Apunta a la entrada de la pagina solicitada
    mmu->total_refs++;                               // Contabiliza una referencia mas en el sistema

    if (entry->present == 1) {                       // Caso 1: Bit de Presencia P == 1 -> PAGE HIT
        mmu->total_hits++;                           // Incrementa el total de aciertos de pagina
        entry->last_used_tick = current_tick;        // Actualiza marca de ultimo uso (vital para LRU)
        append_fault_event_locked(mmu, current_tick, pt, page, true, // Registra el Page Hit
                                  entry->frame_id, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex de la MMU
        return true;                                 // Acceso resuelto sin fallo de pagina
    }

    // Caso 2: Bit de Presencia P == 0 -> PAGE FAULT
    mmu->total_faults++;                             // Incrementa el total de fallos de pagina

    int free_frame = -1;                             // Marco libre disponible si aun hay cuota
    if (pt->resident_count < MAX_RESIDENT_FRAMES) {  // Si el proceso ocupa menos de 3 marcos en RAM
        free_frame = find_free_frame_locked(mmu);    // Busca un marco fisico FREE en la RAM global
    }

    if (free_frame >= 0) {                           // Caso 2a: Se asigna un marco libre sin reemplazo
        mmu->frames[free_frame].occupied = true;     // Marca el marco fisico como ocupado
        mmu->frames[free_frame].pid      = pid;      // Asigna propiedad del marco al PID actual
        mmu->frames[free_frame].page_num = page;     // Registra la pagina logica cargada en ese marco

        pt->load_counter++;                          // Incrementa contador monotono de carga del proceso
        entry->present        = 1;                   // Cambia el Bit de Presencia P a 1
        entry->frame_id       = free_frame;          // Enlaza la entrada con el marco fisico asignado
        entry->load_tick      = current_tick;        // Guarda el tick en que fue cargada (FIFO)
        entry->last_used_tick = current_tick;        // Guarda el tick de ultimo acceso (LRU)
        entry->load_seq       = pt->load_counter;    // Guarda la secuencia exacta de carga
        pt->resident_count++;                        // Incrementa el numero de marcos residentes del proceso

        append_fault_event_locked(mmu, current_tick, pt, page, false, // Registra el Page Fault
                                  free_frame, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex de la MMU
        return true;                                 // Acceso completado asignando marco libre
    }

    // Caso 2b: Cuota de 3 marcos llena (o RAM global llena con residentes propios) -> REEMPLAZO LOCAL
    int victim_page = -1;                            // Pagina victima a expulsar
    if (mmu->policy == REPL_LRU) {                   // Si la politica configurada es LRU
        victim_page = repl_select_victim_lru(pt);    // Selecciona la menos recientemente usada
    } else {                                         // Si la politica configurada es FIFO
        victim_page = repl_select_victim_fifo(pt);   // Selecciona la cargada hace mas tiempo
    }

    if (victim_page < 0) {                           // Si no hay marco propio ni libre en RAM global
        append_fault_event_locked(mmu, current_tick, pt, page, false, // Registra fallo sin marco
                                  -1, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex
        return false;                                // No fue posible asignar marco fisico
    }

    PageTableEntry* victim_entry = &pt->entries[victim_page]; // Apunta a la entrada de la victima
    int target_frame = victim_entry->frame_id;       // Marco fisico que liberara la victima

    victim_entry->present        = 0;                // Pone el Bit de Presencia de la victima en 0
    victim_entry->frame_id       = -1;               // Desvincula el marco fisico de la victima
    victim_entry->load_tick      = -1;               // Limpia el tick de carga de la victima
    victim_entry->last_used_tick = -1;               // Limpia el tick de ultimo uso de la victima
    victim_entry->load_seq       = 0;                // Reinicia su secuencia de carga

    mmu->frames[target_frame].occupied = true;       // Mantiene el marco ocupado
    mmu->frames[target_frame].pid      = pid;        // Confirma pertenencia al mismo proceso (local)
    mmu->frames[target_frame].page_num = page;       // Carga la nueva pagina logica en el marco

    pt->load_counter++;                              // Incrementa contador monotono de carga
    entry->present        = 1;                       // Cambia el Bit de Presencia de la nueva pagina a 1
    entry->frame_id       = target_frame;            // Asigna el marco fisico recuperado
    entry->load_tick      = current_tick;            // Registra el tick actual como tick de carga
    entry->last_used_tick = current_tick;            // Registra el tick actual como ultimo acceso
    entry->load_seq       = pt->load_counter;        // Guarda la secuencia de carga

    mmu->total_replacements++;                       // Incrementa el contador global de reemplazos
    append_fault_event_locked(mmu, current_tick, pt, page, false, // Registra Fault + Reemplazo
                              target_frame, true, victim_page, target_frame);

    pthread_mutex_unlock(&mmu->mutex);               // Libera el mutex de la MMU
    return true;                                     // Reemplazo local y acceso completados
}

// Imprime el historial cronologico de Hits/Faults/Reemplazos y estadisticas (comando 'pagefaults')
void mmu_print_pagefaults(MMU* mmu) {
    if (!mmu) return; // Valida puntero nulo

    pthread_mutex_lock(&mmu->mutex); // Bloquea la MMU para imprimir una vista consistente

    printf("\nHISTORIAL DE FALLOS DE PAGINA Y REEMPLAZOS:\n"); // Encabezado del historial
    if (!mmu->fault_log_head) {                                  // Si aun no hay accesos registrados
        printf("[Sin accesos a memoria registrados aun]\n");       // Mensaje informativo
    } else {
        PageFaultEvent* ev = mmu->fault_log_head;                // Inicia recorrido desde el primer evento
        while (ev) {                                             // Recorre cronologicamente todos los eventos
            if (ev->is_hit) {                                    // Formato para Page Hit
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE HIT   -> En Marco %d\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num, ev->frame_id);
            } else if (ev->had_replacement) {                    // Formato para Page Fault con reemplazo
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT (Cuota llena) -> REEMPLAZO\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num);
                printf("  %s: Sale Pag %d (Marco %d), Entra Pag %d\n",
                       mmu_policy_to_string(ev->policy_used),
                       ev->victim_page, ev->victim_frame, ev->page_num);
            } else if (ev->frame_id >= 0) {                      // Formato para Page Fault en marco libre
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT -> Asignado Marco %d\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num, ev->frame_id);
            } else {                                             // Caso excepcional: RAM global sin marcos libres
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT -> Sin marcos libres en RAM\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num);
            }
            ev = ev->next;                                       // Avanza al siguiente evento del historial
        }
    }

    double hit_pct   = (mmu->total_refs > 0) ? ((double)mmu->total_hits   / mmu->total_refs) * 100.0 : 0.0; // % Hits
    double fault_pct = (mmu->total_refs > 0) ? ((double)mmu->total_faults / mmu->total_refs) * 100.0 : 0.0; // % Faults

    printf("\nRESUMEN DE MEMORIA:\n"); // Encabezado del resumen estadistico
    printf("- Total Referencias  : %d\n", mmu->total_refs);                          // Total de accesos
    printf("- Page Hits          : %d (%.1f%%)\n", mmu->total_hits, hit_pct);        // Total y % de Hits
    printf("- Page Faults        : %d (%.1f%%)\n", mmu->total_faults, fault_pct);    // Total y % de Faults
    printf("- Total Reemplazos   : %d\n\n", mmu->total_replacements);                // Total de reemplazos

    pthread_mutex_unlock(&mmu->mutex); // Libera el mutex de la MMU
}
