#include <filedialogbridge/filedialogbridge.h>

int main()
{
    filedialogbridge_result result{};
    return result.paths == nullptr &&
           filedialogbridge_destroy(nullptr) == FILEDIALOGBRIDGE_OK &&
           filedialogbridge_error_message(FILEDIALOGBRIDGE_OK)[0] != '\0' ? 0 : 1;
}
