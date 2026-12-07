// Custom (OGX-Mini-improved): a device wiped while one of its timers is still in BTstack's run loop
// list (Bluepad32 patch bluepad32_timer_teardown.diff). 2026-12-06, Pico 2 W v1.6.1: hard fault in
// btstack_run_loop_base_process_timers with PC = 0, a DS4 parser rumble timer left in the list
// when the DS4's device was deleted (memset) during a rumble. Uses BTstack's real run loop list.
#include <stdio.h>
#include <string.h>

#include "btstack_run_loop.h"
#include "uni_timer_teardown.h"

static int s_failures;
#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) {                                                    \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            s_failures++;                                                 \
        }                                                                 \
    } while (0)

static uint32_t s_now;
static uint32_t now_ms(void) { return s_now; }
static void set_timer(btstack_timer_source_t* ts, uint32_t ms) { ts->timeout = s_now + ms; }
static const btstack_run_loop_t k_loop = {
    .init = btstack_run_loop_base_init,
    .set_timer = set_timer,
    .add_timer = btstack_run_loop_base_add_timer,
    .remove_timer = btstack_run_loop_base_remove_timer,
    .get_time_ms = now_ms,
};

// The shape that matters: timers embedded in a device, some in its parser data.
typedef struct {
    btstack_timer_source_t connection_timer;
    btstack_timer_source_t name_timer;
    uint8_t other[40];
    uint8_t parser_data[64];  // a parser's rumble timers live here
} fake_device_t;

static int s_fired;
static void on_timer(btstack_timer_source_t* ts) { (void)ts; s_fired++; }

static void arm(btstack_timer_source_t* ts, uint32_t ms) {
    btstack_run_loop_set_timer_handler(ts, on_timer);
    btstack_run_loop_set_timer(ts, ms);
    btstack_run_loop_add_timer(ts);
}

static int count_timers(void) {
    int n = 0;
    for (btstack_linked_item_t* it = btstack_run_loop_base_timers; it; it = it->next)
        n++;
    return n;
}

static bool null_handler_in_list(void) {
    for (btstack_linked_item_t* it = btstack_run_loop_base_timers; it; it = it->next)
        if (((btstack_timer_source_t*)it)->process == NULL)
            return true;
    return false;
}

int main(void) {
    btstack_run_loop_init(&k_loop);

    // Without the teardown: the old delete removed only connection_timer, then wiped the device.
    {
        static fake_device_t d;
        btstack_timer_source_t* rumble = (btstack_timer_source_t*)&d.parser_data[8];
        arm(&d.connection_timer, 1000);
        arm(rumble, 50);
        btstack_run_loop_remove_timer(&d.connection_timer);
        memset(&d, 0, sizeof(d));
        CHECK(null_handler_in_list());  // what then fired with PC = 0
        btstack_run_loop_base_init();   // reset the list for the next case
    }

    // With the teardown: every timer inside the device leaves the list, the others stay and fire.
    {
        static fake_device_t a, b;
        static btstack_timer_source_t outside;
        btstack_timer_source_t* a_rumble = (btstack_timer_source_t*)&a.parser_data[8];
        btstack_timer_source_t* a_rumble2 = (btstack_timer_source_t*)&a.parser_data[8 + sizeof(btstack_timer_source_t)];
        btstack_timer_source_t* b_rumble = (btstack_timer_source_t*)&b.parser_data[8];
        arm(&outside, 30);
        arm(&a.connection_timer, 1000);
        arm(&a.name_timer, 500);
        arm(a_rumble, 50);
        arm(a_rumble2, 60);
        arm(b_rumble, 40);
        CHECK(count_timers() == 6);

        uni_timer_teardown_inside(&a, sizeof(a));
        memset(&a, 0, sizeof(a));
        CHECK(count_timers() == 2);  // outside and b's rumble
        CHECK(!null_handler_in_list());

        s_fired = 0;
        s_now = 2000;
        btstack_run_loop_base_process_timers(s_now);
        CHECK(s_fired == 2);
        CHECK(count_timers() == 0);

        // A device with nothing in the list: no change.
        uni_timer_teardown_inside(&b, sizeof(b));
        CHECK(count_timers() == 0);
    }

    printf("test_timer_teardown: %s\n", s_failures ? "FAILED" : "OK");
    return s_failures ? 1 : 0;
}
