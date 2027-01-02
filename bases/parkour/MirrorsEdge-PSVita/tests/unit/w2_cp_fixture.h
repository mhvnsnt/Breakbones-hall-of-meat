#pragma once
#include "core/scenario.h"

void configure_w2_cp(amr::ScenarioOptions& opt, const std::string& lane);
void run_w2_cp_vectors(const amr::ScenarioFrame& f);
