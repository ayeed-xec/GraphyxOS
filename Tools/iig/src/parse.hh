// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

#pragma once

#include <string>
#include <vector>

#include "model.hh"

namespace iig {

// Parse one .iig with libclang using `clangArgs` (everything after `--`).
// On failure `error` says why and `unit` is untouched.
bool parse(const std::string &path, const std::string &framework,
    const std::vector<std::string> &clangArgs, Unit &unit, std::string &error);

}  // namespace iig
