#include "ui/battery_level.h"
#include <assert.h>

int main(void)
{
    for (int n = 1; n <= 3; ++n) {
        int boundary = n * 25;
        assert(battery_bars(boundary, 0) == n);
        assert(battery_bars(boundary + 1, 0) == n + 1);
        assert(battery_bars(boundary + 1, n) == n);
        assert(battery_bars(boundary + 2, n) == n + 1);
        assert(battery_bars(boundary, n + 1) == n + 1);
        assert(battery_bars(boundary - 1, n + 1) == n);
    }
    assert(battery_bars(5, 4) == 0);
    assert(battery_bars(6, 0) == 1);
    assert(battery_bars(100, 1) == 4);
    assert(battery_bars(10, 4) == 1);
    return 0;
}
