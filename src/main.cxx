#include "scalps/cli.hxx"

#include <iostream>

int main(int argc, char **argv) {
    return scalps::run(argc, argv, std::cout, std::cerr);
}
