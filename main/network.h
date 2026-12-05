#pragma once
#include "cJSON.h"
void start_network();
cJSON *network_status();
void save_network(cJSON *configuration);
