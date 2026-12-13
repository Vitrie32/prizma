#include <prizma.h>
#include <stdio.h>
#include <stdlib.h>

static const char *state_name(uint32_t state) {
    switch (state) {
    case PRIZMA_PROC_RUNNING: return "çalışıyor";
    case PRIZMA_PROC_SLEEPING: return "uyuyor";
    case PRIZMA_PROC_ZOMBIE: return "sonlandı";
    default: return "?";
    }
}

int main(void) {
    struct prizma_procinfo *list = NULL;
    for (size_t cap = 16; cap <= SIZE_MAX / sizeof(*list); cap *= 2) {
        void *grown = realloc(list, cap * sizeof(*list));
        if (!grown) break;
        list = grown;
        int64_t n = proclist(list, cap);
        if (n < 0) { printf("ps: süreçler okunamadı (%ld)\n", n); free(list); return 1; }
        if ((size_t)n == cap) continue;
        puts("PID   PPID  DURUM       BELLEK (KiB)  AD");
        for (int64_t i = 0; i < n; i++)
            printf("%-5u %-5u %-9s %8lu  %.32s\n", list[i].pid, list[i].ppid,
                   state_name(list[i].state), list[i].mem_bytes / 1024, list[i].name);
        free(list);
        return 0;
    }
    free(list);
    puts("ps: bellek yetersiz");
    return 1;
}
