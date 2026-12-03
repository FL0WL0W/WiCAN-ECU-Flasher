#pragma once
using gpio_num_t=int;
constexpr int GPIO_MODE_OUTPUT=1;
inline int gpio_set_level(int,int) { return 0; }
inline int gpio_reset_pin(int) { return 0; }
inline int gpio_set_direction(int,int) { return 0; }
