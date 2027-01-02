#include "assistlexflow/assistlexflow.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            fprintf(stderr, "alf_c99_smoke_test failed: %s\n", #cond);       \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main(void) {
    alf_hardware_profile_t hw;
    alf_optimization_config_t cfg;
    alf_optimizer_t * opt = NULL;
    const char * ver = alf_version();
    uint32_t abi = alf_abi_version();

    CHECK(ver != NULL && strcmp(ver, ALF_VERSION_STRING) == 0);
    CHECK(abi == ALF_ABI_VERSION);
    CHECK(abi == 0x020000u);

    memset(&hw, 0, sizeof(hw));
    CHECK(alf_get_hardware_profile(&hw) == ALF_ERR_INVALID_ARG);
    CHECK(alf_last_error_code() == ALF_ERR_INVALID_ARG);
    hw.struct_size = (uint32_t)sizeof(hw);
    CHECK(alf_get_hardware_profile(&hw) == ALF_OK);
    CHECK(hw.cpu_cores >= 1);
    CHECK(hw.ram_total_mb > 0);

    cfg = alf_optimization_config_default();
    CHECK(alf_optimizer_create(&cfg, &opt) == ALF_OK);
    CHECK(opt != NULL);
    alf_optimizer_free(opt);

    printf("alf_c99_smoke_test OK (%s ABI 0x%06x)\n", ver, (unsigned)abi);
    return 0;
}
