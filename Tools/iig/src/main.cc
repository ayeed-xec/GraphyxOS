// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// iig: the interface generator for the .iig dialect. See Docs/spec/iig.md for
// the command line, the generated names and what each one answers in
// Kernel/xnu. The kernel makefile invokes it as
//
//   iig --def X.iig --header X.h --impl X.iig.cpp --framework-name F -- <clang>
//
// and every flag before the first `--` that this tool does not know is ignored
// on purpose: the make line may grow without breaking the generator.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "emit.hh"
#include "model.hh"
#include "parse.hh"

namespace {

struct Options {
	std::string def;
	std::string header;
	std::string impl;
	std::string framework;
	bool dumpModel = false;
	std::vector<std::string> clangArgs;
};

void usage() {
	std::fprintf(stderr,
	    "usage: iig --def <input.iig> [--header <out.h>] [--impl <out.iig.cpp>]\n"
	    "           [--framework-name <name>] [--dump-model] -- <clang flags>\n");
}

}  // namespace

int main(int argc, char **argv) {
	Options opt;
	bool afterDashDash = false;

	for (int i = 1; i < argc; i++) {
		const char *a = argv[i];
		if (afterDashDash) {
			opt.clangArgs.push_back(a);
			continue;
		}
		if (std::strcmp(a, "--") == 0) {
			afterDashDash = true;
			continue;
		}
		if (std::strcmp(a, "--def") == 0 && i + 1 < argc) {
			opt.def = argv[++i];
		} else if (std::strcmp(a, "--header") == 0 && i + 1 < argc) {
			opt.header = argv[++i];
		} else if (std::strcmp(a, "--impl") == 0 && i + 1 < argc) {
			opt.impl = argv[++i];
		} else if (std::strcmp(a, "--framework-name") == 0 && i + 1 < argc) {
			opt.framework = argv[++i];
		} else if (std::strncmp(a, "--target=", 9) == 0) {
			// libclang's own default is the build host, which off Darwin
			// is not a target the kernel's headers know.
			opt.clangArgs.push_back(a);
		} else if (std::strcmp(a, "--dump-model") == 0) {
			opt.dumpModel = true;
		} else if (std::strcmp(a, "--help") == 0 || std::strcmp(a, "-h") == 0) {
			usage();
			return 0;
		}
		// Anything else, with or without a value, is left for the kernel
		// makefile to keep passing: accepting it is what lets that line grow.
	}

	if (opt.def.empty()) {
		usage();
		std::fprintf(stderr, "iig: error: --def is required\n");
		return 2;
	}
	if (opt.framework.empty()) {
		opt.framework = "DriverKit";
	}

#ifdef IIG_RESOURCE_DIR
	// libclang can take its own headers (stdint.h) from a path relative to the
	// working directory; name the directory of the clang this was built with.
	// First, so a -resource-dir the caller passes still wins.
	opt.clangArgs.insert(opt.clangArgs.begin(), "-resource-dir=" IIG_RESOURCE_DIR);
#endif

	std::string error;
	iig::Unit unit;
	if (!iig::parse(opt.def, opt.framework, opt.clangArgs, unit, error)) {
		std::fprintf(stderr, "iig: error: %s\n", error.c_str());
		return 1;
	}

	if (opt.dumpModel) {
		std::string text = iig::dump(unit);
		std::fwrite(text.data(), 1, text.size(), stdout);
		return 0;
	}

	if (opt.header.empty() && opt.impl.empty()) {
		usage();
		std::fprintf(stderr, "iig: error: nothing to write: pass --header or --impl\n");
		return 2;
	}
	if (!opt.header.empty()) {
		std::string text = iig::emitHeader(unit);
		if (!iig::writeFile(opt.header, text, error)) {
			std::fprintf(stderr, "iig: error: %s\n", error.c_str());
			return 1;
		}
	}
	if (!opt.impl.empty()) {
		std::string text = iig::emitImpl(unit);
		if (!iig::writeFile(opt.impl, text, error)) {
			std::fprintf(stderr, "iig: error: %s\n", error.c_str());
			return 1;
		}
	}
	return 0;
}
