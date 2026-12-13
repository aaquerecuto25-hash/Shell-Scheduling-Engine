// ============================================================================
// MODULO 12: Gestion de Tablas de Paginas y Secuencia de Referencias
// Issue #17 - Implementacion de registro, busqueda, impresion y limpieza
// ============================================================================

#include "page_table.h" // Incluye las declaraciones de funciones del Modulo 12

// Busca una Tabla de Paginas por PID asumiendo que mmu->mutex ya esta bloqueado
PageTable* pt_find_by_pid_locked(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return NULL; // Valida puntero MMU y PID positivo

    PageTable* curr = mmu->page_tables; // Comienza desde la cabeza de la lista de tablas
    while (curr) {                      // Recorre todas las tablas registradas
        if (curr->pid == pid) {         // Compara el PID buscado con el de la tabla actual
            return curr;                // Retorna el puntero si hay coincidencia
        }
        curr = curr->next;              // Avanza a la siguiente tabla de paginas
    }
    return NULL; // Retorna NULL si el PID no tiene tabla registrada
}

// Consulta de forma hilo-segura si un PID esta registrado en la MMU
bool pt_exists(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return false; // Verifica argumentos validos

    pthread_mutex_lock(&mmu->mutex);                           // Bloquea el mutex de la MMU
    bool found = (pt_find_by_pid_locked(mmu, pid) != NULL);    // Busca si existe la tabla
    pthread_mutex_unlock(&mmu->mutex);                         // Libera el mutex de la MMU
    return found;                                              // Devuelve resultado booleano
}

// Crea la Tabla de Paginas de un proceso, calcula paginas y genera ref_string aleatoria
bool pt_register_process(MMU* mmu, int pid, const char* name, int tam_kb, int burst_time) {
    if (!mmu || pid <= 0 || !name || tam_kb <= 0 || burst_time <= 0) { // Valida todos los parametros
        return false; // Retorna fallo si algun parametro es invalido
    }

    // Calcula total_pages = ceil(tam_kb / 8.0) usando aritmetica entera exacta
    int total_pages = (tam_kb + PAGE_SIZE_KB - 1) / PAGE_SIZE_KB; // Redondeo hacia arriba

    PageTable* pt = (PageTable*)malloc(sizeof(PageTable)); // Reserva memoria para la estructura PageTable
    if (!pt) {                                             // Comprueba si fallo malloc
        perror("[MMU]: Error al asignar PageTable");       // Muestra error de sistema
        return false;                                      // Retorna falso sin filtrar memoria
    }

    pt->entries = (PageTableEntry*)malloc((size_t)total_pages * sizeof(PageTableEntry)); // Reserva entradas
    if (!pt->entries) {                                    // Comprueba si fallo malloc de entradas
        perror("[MMU]: Error al asignar entradas de pagina"); // Muestra error
        free(pt);                                          // Libera la estructura PageTable ya reservada
        return false;                                      // Retorna falso
    }

    pt->ref_string = (int*)malloc((size_t)burst_time * sizeof(int)); // Reserva arreglo de referencias
    if (!pt->ref_string) {                                 // Comprueba si fallo malloc de ref_string
        perror("[MMU]: Error al asignar secuencia de referencias"); // Muestra error
        free(pt->entries);                                 // Libera arreglo de entradas
        free(pt);                                          // Libera la estructura PageTable
        return false;                                      // Retorna falso
    }

    pt->pid = pid;                                         // Vincula la tabla al proceso mediante su PID
    strncpy(pt->process_name, name, MAX_NAME_LEN - 1);     // Copia el nombre del proceso de forma segura
    pt->process_name[MAX_NAME_LEN - 1] = '\0';             // Asegura terminador nulo al final de la cadena
    pt->tam_kb         = tam_kb;                           // Almacena el tamano logico en KB
    pt->total_pages    = total_pages;                      // Guarda el total de paginas logicas
    pt->resident_count = 0;                                // Inicialmente 0 marcos residentes en RAM
    pt->load_counter   = 0;                                // Inicializa contador de secuencia FIFO
    pt->ref_length     = burst_time;                       // La longitud de ref_string es igual a burst_time
    pt->next           = NULL;                             // Inicializa enlace de lista enlazada en NULL

    for (int i = 0; i < total_pages; i++) {                // Inicializa cada pagina logica de la tabla
        pt->entries[i].logical_page   = i;                 // Asigna numero de pagina logica (0..total-1)
        pt->entries[i].frame_id       = -1;                // Sin marco fisico asignado inicialmente
        pt->entries[i].present        = 0;                 // Bit de Presencia P = 0 (no esta en RAM)
        pt->entries[i].load_tick      = -1;                // Sin tick de carga registrado
        pt->entries[i].last_used_tick = -1;                // Sin tick de ultimo uso registrado
        pt->entries[i].load_seq       = 0;                 // Sin orden de carga asignado
    }

    for (int i = 0; i < burst_time; i++) {                 // Genera una referencia por cada tick de burst
        pt->ref_string[i] = rand() % total_pages;          // Valor aleatorio en [0, total_pages - 1]
    }

    pthread_mutex_lock(&mmu->mutex);                       // Bloquea la MMU para insertar la tabla

    if (!mmu->page_tables) {                               // Si la lista de tablas esta vacia
        mmu->page_tables = pt;                             // La nueva tabla pasa a ser la cabeza
    } else {                                               // Si ya existen tablas registradas
        PageTable* tail = mmu->page_tables;                // Inicia recorrido desde la cabeza
        while (tail->next) {                               // Avanza hasta el ultimo nodo de la lista
            tail = tail->next;                             // Siguiente nodo
        }
        tail->next = pt;                                   // Inserta la nueva tabla al final (orden PID)
    }

    pthread_mutex_unlock(&mmu->mutex);                     // Libera el mutex de la MMU
    return true;                                           // Registro completado con exito
}

// Imprime la Tabla de Paginas y secuencia de referencias de un proceso (comando 'pagetable')
void pt_print(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return; // Valida parametros

    pthread_mutex_lock(&mmu->mutex); // Bloquea la MMU para leer estado consistente

    PageTable* pt = pt_find_by_pid_locked(mmu, pid); // Busca la tabla del PID solicitado
    if (!pt) {                                       // Si no existe ese PID en la MMU
        pthread_mutex_unlock(&mmu->mutex);           // Libera el mutex antes de salir
        printf("[ERROR]: No existe tabla de paginas para el PID %d en la MMU.\n", pid); // Error
        return;                                      // Sale de la funcion
    }

    ReplacementPolicy pol = mmu->policy; // Lee la politica activa para decidir la columna Info

    printf("\n=================================================================\n"); // Borde superior
    printf("TABLA DE PAGINAS - Proceso: %s (PID: %d)\n", pt->process_name, pt->pid);   // Titulo
    printf("Tamano: %d KB | Total Paginas: %d | Marcos: %d/%d\n",                      // Resumen de tamano
           pt->tam_kb, pt->total_pages, pt->resident_count, MAX_RESIDENT_FRAMES);
    printf("Secuencia Generada (%d ticks): [", pt->ref_length);                        // Inicio ref_string
    for (int i = 0; i < pt->ref_length; i++) {                                         // Recorre referencias
        printf("%d%s", pt->ref_string[i], (i < pt->ref_length - 1) ? ", " : "");       // Imprime separadas por coma
    }
    printf("]\n");                                                                     // Cierra corchete
    printf("=================================================================\n");      // Separador
    printf("Pag. Logica | Marco Fisico | Bit Presencia (P) | Info (Carga/Uso)\n");     // Cabecera de tabla
    printf("-----------------------------------------------------------------\n");      // Linea divisoria

    for (int i = 0; i < pt->total_pages; i++) {            // Recorre todas las paginas logicas
        PageTableEntry* e = &pt->entries[i];               // Puntero a la entrada de pagina actual
        char frame_buf[16];                                // Buffer para mostrar marco o "-"
        char info_buf[40];                                 // Buffer para la columna Info

        if (e->present == 1 && e->frame_id >= 0) {         // Si la pagina reside actualmente en RAM
            snprintf(frame_buf, sizeof(frame_buf), "%d", e->frame_id); // Formatea el numero de marco
            if (pol == REPL_LRU) {                         // Si la politica es LRU muestra ultimo uso
                snprintf(info_buf, sizeof(info_buf), "Ultimo uso: tick %d", e->last_used_tick);
            } else {                                       // Si la politica es FIFO muestra tick de carga
                snprintf(info_buf, sizeof(info_buf), "Tick carga: %d", e->load_tick);
            }
        } else {                                           // Si la pagina NO esta cargada (P == 0)
            snprintf(frame_buf, sizeof(frame_buf), "-");   // Muestra guion en Marco Fisico
            snprintf(info_buf, sizeof(info_buf), "No cargada"); // Indica que no esta en RAM
        }

        printf("%-11d | %-12s | %-17d | %s\n",             // Imprime fila formateada
               e->logical_page, frame_buf, e->present, info_buf);
    }
    printf("=================================================================\n\n");    // Borde inferior

    pthread_mutex_unlock(&mmu->mutex); // Libera el mutex de la MMU
}

// Libera toda la memoria dinamica de todas las tablas de paginas (con mutex tomado)
void pt_destroy_all(MMU* mmu) {
    if (!mmu) return; // Valida puntero nulo

    PageTable* curr = mmu->page_tables; // Toma inicio de la lista de tablas
    while (curr) {                      // Recorre toda la lista enlazada
        PageTable* next = curr->next;   // Guarda puntero al siguiente nodo antes de liberar
        free(curr->entries);            // Libera el arreglo dinamico de entradas
        free(curr->ref_string);         // Libera el arreglo de secuencia de referencias
        free(curr);                     // Libera la estructura PageTable
        curr = next;                    // Avanza al siguiente nodo
    }
    mmu->page_tables = NULL; // Deja la lista de tablas en NULL
}
