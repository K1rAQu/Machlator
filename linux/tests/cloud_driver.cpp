// One game session of a device: driver <data_dir> <Steam mode at start> <Steam mode at the end> <what the game does>
#include "host_cloud.hpp"

#include <cstdlib>
#include <string>

int main(int argc, char** argv) {
    if (argc < 5) return 2;
    setenv("FAKE_MODE", argv[2], 1);
    machlator::linux_host::cloud_pull(argv[1], "com.example.game");
    if (std::system(argv[4]) != 0) return 3;
    setenv("FAKE_MODE", argv[3], 1);
    machlator::linux_host::cloud_push();
    return 0;
}
