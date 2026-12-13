#include <prizma.h>
#include <stdio.h>

static void ip(const char *label, uint32_t v) {
    printf("%-10s %u.%u.%u.%u\n", label, v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255);
}

int main(void) {
    struct prizma_netinfo n;
    if (netinfo(&n) < 0) { puts("Ağ bilgisi alınamadı"); return 1; }
    printf("Durum      %s\n", n.up ? "bağlı" : "bağlı değil");
    printf("MAC        %02x:%02x:%02x:%02x:%02x:%02x\n", n.mac[0], n.mac[1], n.mac[2], n.mac[3], n.mac[4], n.mac[5]);
    ip("Adres", n.ip); ip("Ağ maskesi", n.netmask); ip("Ağ geçidi", n.gateway); ip("DNS", n.dns);
    printf("Paketler   %lu alındı, %lu gönderildi\n", (unsigned long)n.rx_packets, (unsigned long)n.tx_packets);
    return 0;
}
