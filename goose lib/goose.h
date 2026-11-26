#pragma once

#include <cstddef>

namespace goose {

void enable();
void disable();
void reset();
size_t used();
void help();

}

#define goose_on goose::enable()
#define goose_off goose::disable()
#define goose_help goose::help()
