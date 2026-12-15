#include "batch_loader.h"

typedef struct {
    char name[MAX_NAME_LEN];
    int burst;
    int priority;
    int arrival;
    int tam_kb;
} BatchEntry;

static char* trim_whitespace(char* str) {
    if (!str) return NULL;
    while (isspace((unsigned char)*str)) str++;
    if (*str == '\0') return str;
    char* end = str + strlen(str) - 1;
    while (end > str && isspace((unsigned char)*end)) end--;
    end[1] = '\0';
    return str;
}

static bool parse_nonneg_int(const char* str, int* out, bool allow_zero) {
    if (!str || str[0] == '\0') return false;
    for (int i = 0; str[i] != '\0'; i++) {
        if (!isdigit((unsigned char)str[i])) return false;
    }
    errno = 0;
    long val = strtol(str, NULL, 10);
    if (errno == ERANGE || val > INT_MAX) return false;
    if (!allow_zero && val <= 0) return false;
    *out = (int)val;
    return true;
}

static bool split_five_fields(char* line, char* fields[5]) {
    char* cursor = line;
    for (int i = 0; i < 4; i++) {
        char* comma = strchr(cursor, ',');
        if (!comma) return false;
        *comma = '\0';
        fields[i] = trim_whitespace(cursor);
        cursor = comma + 1;
    }
    if (strchr(cursor, ',') != NULL) return false;
    fields[4] = trim_whitespace(cursor);
    return true;
}

int batch_load_file(const char* filepath,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes_queue,
                    MMU* mmu,
                    int current_tick) {
    if (!filepath || !ready_queue || !pending_queue || !mmu) {
        printf("[ERROR]: Parametros invalidos para carga por lotes.\n");
        return -1;
    }

    FILE* file = fopen(filepath, "r");
    if (!file) {
        printf("[ERROR]: No se pudo abrir el archivo '%s'. Verifique la existencia de la ruta.\n",
               filepath);
        return -1;
    }

    size_t capacity = 16;
    size_t count = 0;
    BatchEntry* entries = (BatchEntry*)malloc(capacity * sizeof(BatchEntry));
    if (!entries) {
        fclose(file);
        perror("[ERROR]: Memoria insuficiente para cargar archivo");
        return -1;
    }

    char line[512];
    int line_number = 0;
    bool format_error = false;

    while (fgets(line, sizeof(line), file)) {
        line_number++;
        size_t len = strlen(line);
        if (len == sizeof(line) - 1 && line[len - 1] != '\n' && !feof(file)) {
            printf("[ERROR DE FORMATO]: Linea %d excede el maximo permitido.\n", line_number);
            format_error = true;
            break;
        }

        char* trimmed = trim_whitespace(line);
        if (trimmed[0] == '\0' || trimmed[0] == '#') {
            continue;
        }

        char* fields[5];
        if (!split_five_fields(trimmed, fields)) {
            printf("[ERROR DE FORMATO]: Linea %d invalida. Se esperan 5 campos: NOMBRE, BURST, PRIORIDAD, ARRIVAL, TAM_KB.\n",
                   line_number);
            format_error = true;
            break;
        }

        const char* name = fields[0];
        if (name[0] == '\0' || strlen(name) >= MAX_NAME_LEN) {
            printf("[ERROR DE FORMATO]: Linea %d con nombre vacio o demasiado largo.\n", line_number);
            format_error = true;
            break;
        }
        bool name_has_space = false;
        for (size_t i = 0; name[i] != '\0'; i++) {
            if (isspace((unsigned char)name[i])) {
                name_has_space = true;
                break;
            }
        }
        if (name_has_space) {
            printf("[ERROR DE FORMATO]: Linea %d contiene espacios en el nombre '%s'.\n",
                   line_number, name);
            format_error = true;
            break;
        }

        int burst = 0;
        int priority = 0;
        int arrival = 0;
        int tam_kb = 0;

        if (!parse_nonneg_int(fields[1], &burst, false)) {
            printf("[ERROR DE FORMATO]: Linea %d con BURST invalido ('%s'). Debe ser entero > 0.\n",
                   line_number, fields[1]);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[2], &priority, false) ||
            priority < MIN_PRIORITY || priority > MAX_PRIORITY) {
            printf("[ERROR DE FORMATO]: Linea %d con PRIORIDAD invalida ('%s'). Debe ser entero entre %d y %d.\n",
                   line_number, fields[2], MIN_PRIORITY, MAX_PRIORITY);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[3], &arrival, true)) {
            printf("[ERROR DE FORMATO]: Linea %d con ARRIVAL invalido ('%s'). Debe ser entero >= 0.\n",
                   line_number, fields[3]);
            format_error = true;
            break;
        }

        if (!parse_nonneg_int(fields[4], &tam_kb, false)) {
            printf("[ERROR DE FORMATO]: Linea %d con TAM_KB invalido ('%s'). Debe ser entero > 0.\n",
                   line_number, fields[4]);
            format_error = true;
            break;
        }

        if (count == capacity) {
            capacity *= 2;
            BatchEntry* resized = (BatchEntry*)realloc(entries, capacity * sizeof(BatchEntry));
            if (!resized) {
                perror("[ERROR]: Memoria insuficiente");
                format_error = true;
                break;
            }
            entries = resized;
        }

        strncpy(entries[count].name, name, MAX_NAME_LEN - 1);
        entries[count].name[MAX_NAME_LEN - 1] = '\0';
        entries[count].burst    = burst;
        entries[count].priority = priority;
        entries[count].arrival  = arrival;
        entries[count].tam_kb   = tam_kb;
        count++;
    }

    fclose(file);

    if (format_error) {
        free(entries);
        printf("[ERROR]: Carga abortada por errores de formato en '%s'.\n", filepath);
        return -1;
    }

    if (count == 0) {
        free(entries);
        printf("[ADVERTENCIA]: El archivo '%s' no contiene procesos validos para cargar.\n", filepath);
        return 0;
    }

    int loaded_count = 0;
    int base_tick = (current_tick >= 0) ? current_tick : 0;

    for (size_t i = 0; i < count; i++) {
        int actual_arrival = base_tick + entries[i].arrival;
        Process* proc = pcb_create(entries[i].name,
                                   entries[i].burst,
                                   entries[i].priority,
                                   actual_arrival);
        if (!proc) continue;

        if (!pt_register_process(mmu, proc->pid, proc->name, entries[i].tam_kb, proc->burst_time)) {
            pcb_destroy(proc);
            continue;
        }

        if (all_processes_queue) {
            queue_enqueue(all_processes_queue, proc);
        }

        if (entries[i].arrival == 0) {
            proc->state = PROCESS_STATE_READY;
            queue_enqueue(ready_queue, proc);
        } else {
            proc->state = PROCESS_STATE_NEW;
            queue_enqueue(pending_queue, proc);
        }

        loaded_count++;
    }

    free(entries);
    printf("[BATCH]: Se cargaron e insertaron %d proceso(s) exitosamente desde '%s' (con tablas en MMU).\n",
           loaded_count, filepath);
    return loaded_count;
}
