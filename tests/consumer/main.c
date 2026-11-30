#include <filedialogbridge/filedialogbridge.h>

int main(void)
{
    filedialogbridge_options options = { .kind = FILEDIALOGBRIDGE_OPEN };
    return options.kind == FILEDIALOGBRIDGE_OPEN &&
           filedialogbridge_cancel(NULL) == FILEDIALOGBRIDGE_OK &&
           filedialogbridge_error_message(FILEDIALOGBRIDGE_OK)[0] != '\0' ? 0 : 1;
}
