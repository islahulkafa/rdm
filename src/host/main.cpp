#include "host/native_messaging.hpp"

#include "os/paths.hpp"
#include "os/pipe.hpp"

#include <fcntl.h>
#include <io.h>
#include <iostream>

int main() {
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);

    const bool portable = rdm::IsPortableMode();
    const std::wstring pipe_name = rdm::DefaultPipeName(portable);
    while (rdm::ProcessNativeMessageOnce(std::cin, std::cout, pipe_name)) {
    }
    return 0;
}
