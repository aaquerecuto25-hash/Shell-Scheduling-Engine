// ============================================================================
// MODULO 7 (Fase I) + MODULO 15 (Fase II): Carga por Lotes Extendida (5 cols)
// Issue #20 - Validacion estricta de 5 columnas y registro automatico en MMU
// ============================================================================

#include "batch_loader.h" // Incluye declaracion de batch_load_file y headers de MMU

// Estructura temporal para validar todo el archivo antes de insertar procesos
typedef struct {
    char name[MAX_NAME_LEN]; // Nombre del proceso sin espacios
    int burst;               // Rafaga de CPU en ticks (> 0)
    int priority;            // Prioridad del proceso (1 a 5)
    int arrival;             // Tiempo relativo/simulado de llegada (>= 0)
    int tam_kb;              // Modulo 15: Tamano del proceso en KB (> 0)
} BatchEntry;

// Elimina espacios, tabulaciones y saltos de linea al inicio y final de una cadena
static char* trim_whitespace(char* str) {
    if (!str) return NULL;                       // Protege contra puntero nulo
    while (isspace((unsigned char)*str)) str++;  // Avanza saltando espacios iniciales
    if (*str == '\0') return str;                // Si quedo vacia, la retorna
    char* end = str + strlen(str) - 1;           // Apunta al ultimo caracter
    while (end > str && isspace((unsigned char)*end)) end--; // Retrocede sobre espacios finales
    end[1] = '\0';                               // Coloca terminador nulo tras el ultimo valido
    return str;                                  // Retorna puntero al inicio limpio
}

// Convierte una cadena de digitos en entero positivo (o >= 0 si allow_zero es true)
static bool parse_nonneg_int(const char* str, int* out, bool allow_zero) {
    if (!str || str[0] == '\0') return false;    // Rechaza nulo o cadena vacia
    for (int i = 0; str[i] != '\0'; i++) {       // Recorre caracter por caracter
        if (!isdigit((unsigned char)str[i])) return false; // Solo permite digitos 0-9
    }
    errno = 0;                                   // Limpia errno antes de strtol
    long val = strtol(str, NULL, 10);            // Convierte en base 10 detectando desbordamiento
    if (errno == ERANGE || val > INT_MAX) return false; // Rechaza overflow de int
    if (!allow_zero && val <= 0) return false;   // Si no permite 0, exige valor > 0
    *out = (int)val;                             // Almacena el entero validado
    return true;                                 // Conversion exitosa
}

// Divide una linea CSV en exactamente 5 columnas separadas por coma
static bool split_five_fields(char* line, char* fields[5]) {
    char* cursor = line;                         // Cursor de lectura sobre la linea
    for (int i = 0; i < 4; i++) {                // Busca las primeras 4 comas
        char* comma = strchr(cursor, ',');       // Ubica la siguiente coma
        if (!comma) return false;                // Faltan columnas si no hay coma
        *comma = '\0';                           // Corta la subcadena en la coma
        fields[i] = trim_whitespace(cursor);     // Limpia espacios del campo i
        cursor = comma + 1;                      // Avanza despues de la coma
    }
    if (strchr(cursor, ',') != NULL) return false; // Rechaza si hay comas extra (> 5 campos)
    fields[4] = trim_whitespace(cursor);         // Limpia espacios del 5to campo (TAM_KB)
    return true;                                 // Exactamente 5 campos extraidos
}

// Lee, valida e inserta en el sistema y la MMU los procesos de un archivo de lote
int batch_load_file(const char* filepath,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes_queue,
                    MMU* mmu,
                    int current_tick) {
    if (!filepath || !ready_queue || !pending_queue || !mmu) { // Valida punteros requeridos
        printf("[ERROR]: Parametros invalidos para carga por lotes.\n");
        return -1;
    }

    FILE* file = fopen(filepath, "r");           // Abre el archivo en modo lectura
    if (!file) {                                 // Si el archivo no existe o no se puede leer
        printf("[ERROR]: No se pudo abrir el archivo '%s'. Verifique la existencia de la ruta.\n",
               filepath);
        return -1;
    }

    size_t capacity = 16;                        // Capacidad inicial del arreglo temporal
    size_t count = 0;                            // Cantidad de registros validados
    BatchEntry* entries = (BatchEntry*)malloc(capacity * sizeof(BatchEntry)); // Reserva arreglo
    if (!entries) {                              // Verifica fallo de memoria
        fclose(file);
        perror("[ERROR]: Memoria insuficiente para cargar archivo");
        return -1;
    }

    char line[512];                              // Buffer para leer cada linea del archivo
    int line_number = 0;                         // Contador de linea para reportar errores exactos
    bool format_error = false;                   // Bandera de error de sintaxis o rango

    while (fgets(line, sizeof(line), file)) {    // Lee linea por linea hasta EOF
        line_number++;                           // Incrementa numero de linea
        size_t len = strlen(line);               // Mide longitud leida
        if (len == sizeof(line) - 1 && line[len - 1] != '\n' && !feof(file)) { // Linea muy larga
            printf("[ERROR DE FORMATO]: Linea %d excede el maximo permitido.\n", line_number);
            format_error = true;
            break;
        }

        char* trimmed = trim_whitespace(line);   // Limpia espacios alrededor de la linea
        if (trimmed[0] == '\0' || trimmed[0] == '#') { // Ignora lineas vacias y comentarios '#'
            continue;
        }

        char* fields[5];                         // Almacena punteros a los 5 campos de la linea
        if (!split_five_fields(trimmed, fields)) { // Valida formato de exactamente 5 columnas
            printf("[ERROR DE FORMATO]: Linea %d invalida. Se esperan 5 campos: NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB.\n",
                   line_number);
            format_error = true;
            break;
        }

        const char* name = fields[0];            // Primer campo: nombre del proceso
        if (name[0] == '\0' || strlen(name) >= MAX_NAME_LEN) { // Valida longitud del nombre
            printf("[ERROR DE FORMATO]: Linea %d con nombre vacio o demasiado largo.\n", line_number);
            format_error = true;
            break;
        }
        bool name_has_space = false;             // Verifica que el nombre no contenga espacios internos
        for (size_t i = 0; name[i] != '\0'; i++) {
            if (isspace((unsigned char)name[i])) {
                name_has_space = true;
                break;
            }
        }
        if (name_has_space) {                    // Rechaza nombres con espacios
            printf("[ERROR DE FORMATO]: Linea %d contiene espacios en el nombre '%s'.\n",
                   line_number, name);
            format_error = true;
            break;
        }

        int burst = 0;                           // Segundo campo: rafaga de CPU
        int priority = 0;                        // Tercer campo: prioridad (1..5)
        int arrival = 0;                         // Cuarto campo: tiempo de llegada (>= 0)
        int tam_kb = 0;                          // Quinto campo (Modulo 15): tamano en KB (> 0)

        if (!parse_nonneg_int(fields[1], &burst, false)) { // Valida burst > 0
            printf("[ERROR DE FORMATO]: Linea %d con BURST invalido ('%s'). Debe ser entero > 0.\n",
                   line_number, fields[1]);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[2], &priority, false) || // Valida prioridad 1..5
            priority < MIN_PRIORITY || priority > MAX_PRIORITY) {
            printf("[ERROR DE FORMATO]: Linea %d con PRIORIDAD invalida ('%s'). Debe ser entero entre %d y %d.\n",
                   line_number, fields[2], MIN_PRIORITY, MAX_PRIORITY);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[3], &arrival, true)) { // Valida arrival >= 0
            printf("[ERROR DE FORMATO]: Linea %d con ARRIVAL invalido ('%s'). Debe ser entero >= 0.\n",
                   line_number, fields[3]);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[4], &tam_kb, false)) { // Valida tam_kb > 0
            printf("[ERROR DE FORMATO]: Linea %d con TAM_KB invalido ('%s'). Debe ser entero > 0.\n",
                   line_number, fields[4]);
            format_error = true;
            break;
        }

        if (count == capacity) {                 // Redimensiona arreglo dinamico si se llena
            capacity *= 2;
            BatchEntry* resized = (BatchEntry*)realloc(entries, capacity * sizeof(BatchEntry));
            if (!resized) {
                perror("[ERROR]: Memoria insuficiente");
                format_error = true;
                break;
            }
            entries = resized;
        }

        strncpy(entries[count].name, name, MAX_NAME_LEN - 1); // Guarda nombre validado
        entries[count].name[MAX_NAME_LEN - 1] = '\0';         // Terminador nulo
        entries[count].burst    = burst;                      // Guarda rafaga validada
        entries[count].priority = priority;                   // Guarda prioridad validada
        entries[count].arrival  = arrival;                    // Guarda tiempo de llegada
        entries[count].tam_kb   = tam_kb;                     // Guarda tamano en KB
        count++;                                              // Incrementa entradas listas
    }

    fclose(file); // Cierra el archivo tras finalizar la lectura

    if (format_error) { // Si hubo cualquier error de formato, aborta sin cargar nada parcial
        free(entries);
        printf("[ERROR]: Carga abortada por errores de formato en '%s'.\n", filepath);
        return -1;
    }

    if (count == 0) {   // Si el archivo no tenia lineas de procesos
        free(entries);
        printf("[ADVERTENCIA]: El archivo '%s' no contiene procesos validos para cargar.\n", filepath);
        return 0;
    }

    int loaded_count = 0; // Contador de procesos creados y registrados con exito
    int base_tick = (current_tick >= 0) ? current_tick : 0; // Tick base actual del reloj

    for (size_t i = 0; i < count; i++) { // Segunda pasada: crea PCBs y registra tablas en MMU
        int actual_arrival = base_tick + entries[i].arrival; // Calcula arrival absoluto
        Process* proc = pcb_create(entries[i].name,          // Crea el PCB (Modulo 2)
                                   entries[i].burst,
                                   entries[i].priority,
                                   actual_arrival);
        if (!proc) continue;                                 // Si fallo malloc, salta

        // MODULO 15: Registra la Tabla de Paginas y secuencia de referencias ANTES de encolar
        if (!pt_register_process(mmu, proc->pid, proc->name, entries[i].tam_kb, proc->burst_time)) {
            pcb_destroy(proc);                               // Si falla la MMU, limpia el PCB
            continue;
        }

        if (all_processes_queue) {                           // Registra primero en lista global
            queue_enqueue(all_processes_queue, proc);
        }

        if (entries[i].arrival == 0) {                       // Llegada inmediata: pasa a READY
            proc->state = PROCESS_STATE_READY;
            queue_enqueue(ready_queue, proc);
        } else {                                             // Llegada futura: espera en pending
            proc->state = PROCESS_STATE_NEW;
            queue_enqueue(pending_queue, proc);
        }

        loaded_count++;                                      // Incrementa procesos cargados
    }

    free(entries); // Libera el arreglo temporal de lectura
    printf("[BATCH]: Se cargaron e insertaron %d proceso(s) exitosamente desde '%s' (con tablas en MMU).\n",
           loaded_count, filepath);
    return loaded_count; // Retorna total de procesos cargados
}
