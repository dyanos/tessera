#pragma once

#include <iosfwd>
#include <string>

bool readReplCell(std::istream& input, std::ostream& output, std::string& cell);
std::string prepareReplCell(const std::string& cell);
