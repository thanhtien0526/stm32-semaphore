#include "port.h"
#include "sched.h"
#include "app.h"

int main(void) {
    port_init();

    /* Chu ky lay mau 100ms (100000 us), dung counting semaphore (1), dung mutex UART (1) */
    app_datalogger_init(100000u, 1u, 1u);

    while (1) {
        sched_run_once();
    }
}
