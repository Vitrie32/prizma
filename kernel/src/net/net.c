#include <prizma/net.h>
#include <prizma/drivers.h>
#include <prizma/log.h>

struct netif netif;
struct mutex net_lock;

/* The device is polled every timer tick (10 ms): simple, and fast enough for a desktop. */
static void net_thread(void *arg) {
    UNUSED(arg);
    for (;;) {
        mutex_lock(&net_lock);
        netdev_poll(eth_input);
        uint64_t now = timer_uptime_ms();
        dhcp_tick(now);
        tcp_tick(now);
        mutex_unlock(&net_lock);
        thread_sleep_ms(10);
    }
}

void net_init(void) {
    if (!netdev_init()) return;
    dhcp_start();
    thread_create("net", net_thread, NULL, NULL);
}
