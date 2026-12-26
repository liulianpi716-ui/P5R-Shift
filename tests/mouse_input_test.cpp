#include "../runtime/src/mouse_input.h"
extern "C" int mouse_input_test() {
    nx::plat::MouseInput m;
    m.buttons(1);
    m.buttons(0);
    if (m.sample() != 1 || m.sample()) return 1;
    m.buttons(2);
    if (m.sample() != 2 || m.sample() != 2) return 2;
    m.buttons(3);
    m.buttons(1);
    if (m.sample() != 1) return 3;
    m.scroll += 0.5f;
    if (m.take(m.scroll)) return 4;
    m.scroll += 1.5f;
    if (m.take(m.scroll) != 2 || m.take(m.scroll)) return 5;
    m.move(12, -6);
    m.move(-1, -3);
    if (m.take(m.dx) != 11 || m.take(m.dy) != -9 || m.take(m.dx)) return 6;
    m.move(12, 3);
    m.scroll = -2;
    m = {};
    if (m.sample() || m.scroll || m.dx || m.dy) return 7;
    m.buttons(2, true);
    if (!m.cancel || m.sample()) return 8;
    m.cancel = false;
    m.buttons(2, false);
    if (m.cancel || m.sample()) return 9;
    m.buttons(0);
    m.buttons(3, true);
    m.buttons(0);
    if (!m.cancel || m.sample() != 1) return 10;
    return 0;
}
