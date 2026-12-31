#include <assert.h>
#include "update_check.h"
int main(void) {
    assert(upd_compare("0.9.5\n", "0.9.4") == 1);
    assert(upd_compare("v0.10.0", "0.9.4") == 1);
    assert(upd_compare("0.9.4", "0.9.4") == 0);
    assert(upd_compare("0.9.3", "0.9.4") == 0);
    assert(upd_compare("<html>404", "0.9.4") == -1);
    puts("update_check: ok");
    return 0;
}
