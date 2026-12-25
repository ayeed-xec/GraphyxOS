// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#pragma once

#include <string>

#include "model.hh"

namespace iig {

std::string emitHeader(const Unit &unit);
std::string emitImpl(const Unit &unit);

// Write through a temporary file in the same directory and rename, so a failed
// run never leaves a half-written header behind.
bool writeFile(const std::string &path, const std::string &text, std::string &error);

}  // namespace iig
