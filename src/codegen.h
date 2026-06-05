#pragma once

#include <ostream>
#include <string>

// Generate RISC-V assembly from Koopa IR text
void GenerateRiscv(const std::string &ir, std::ostream &os);
