/* Interactive input through stdio: a prompt, fgets, scanf, then end of input. */
#include <stdio.h>
#include <string.h>

int main(void) {
    char name[64];
    printf("Adin? ");
    if (!fgets(name, sizeof(name), stdin)) { printf("girdi yok\n"); return 2; }
    name[strcspn(name, "\r\n")] = 0;
    printf("Merhaba, %s!\n", name);
    int a, b;
    printf("Iki sayi: ");
    if (scanf("%d %d", &a, &b) != 2) { printf("sayi okunamadi\n"); return 3; }
    printf("toplam=%d carpim=%d\n", a + b, a * b);
    int lines = 0, c;
    while ((c = getchar()) != EOF) if (c == '\n') lines++;
    printf("kalan satir: %d\n", lines);
    return 0;
}
