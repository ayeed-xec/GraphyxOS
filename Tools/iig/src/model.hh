// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The parsed model. One Unit per .iig input; the header and impl emitters and
// --dump-model all read only this, so the three cannot drift (Docs/spec/iig.md).

#pragma once

#include <string>
#include <utility>
#include <vector>

namespace iig {

struct Arg {
	std::string type;   // as written, typedefs preserved: "OSAction *"
	std::string name;
	std::string annot;  // "TYPE(OSAction::Cancel)" or "", one per argument
	// The canonical type is an array: IOServiceName is `char[128]`, so the
	// spelling above gives no `[` to see and the cast must add the pointer.
	bool isArray = false;
	// What the marshalled word is cast to. An array parameter decays to a
	// pointer to its element, so a scalar array (`const IODispatchQueueName`,
	// canonical `const char[256]`) casts to `const char *` rather than to a
	// pointer to the array. Empty means the cast uses `type` unchanged.
	std::string castType;
};

struct Method {
	std::string name;
	std::string ret;      // "kern_return_t"
	bool isStatic = false;
	bool isVirtual = false;
	bool isConst = false;  // `M() const`: IOService.iig:527 GetProvider, IOMemoryMap.iig:80
	// The method overrides a virtual of a base class the input can see
	// (IODispatchSource.iig:49 `init() override`). The kernel pastes the
	// declaration into a class body that marks its other overrides, so an
	// unmarked one is -Winconsistent-missing-override there.
	bool isOverride = false;
	bool isPure = false;  // `M() = 0`: the base declares no _Impl of its own
	bool deprecated = false;
	std::vector<Arg> args;
	std::vector<std::string> opts;  // KERNEL, LOCAL, TYPE, QUEUENAME, ...
	std::string typeTarget;         // TYPE(C::M), without the wrapper
};

struct Class {
	std::string name;
	std::string base;  // "OSObject"
	bool kernel = false;   // KERNEL on the class
	bool native = false;   // NATIVE on the class
	bool owned = false;    // the kernel declares this class itself
	std::vector<Method> methods;
	std::vector<Method> functions;  // free functions that EXTENDS this class
};

struct Unit {
	std::string stem;       // "OSObject"
	std::string source;     // "DriverKit/OSObject.iig", no absolute path
	std::string framework;  // "DriverKit"
	std::vector<std::string> includes;  // "DriverKit/OSObject.iig"
	std::vector<std::pair<std::string, std::string>> defines;  // name, value
	std::vector<std::string> implBlocks;  // @iig implementation bodies
	std::vector<std::string> kernelIncludes;  // headers the kernel already has
	std::vector<std::string> forwardTypes;  // declared-but-not-defined names
	std::vector<std::string> decls;  // typedefs/enums/consts, verbatim text
	// Kernel-side spellings from the input's `#if !__IIG` branch, which the
	// __IIG parse never sees: OSObject.iig:127 `typedef OSObject OSContainer`.
	std::vector<std::string> kernelTypedefs;
	std::vector<Class> classes;

	Class *find(const std::string &name);
};

// The model in stable text form, one line per fact, for the snapshots in
// Tests/iig/model/.
std::string dump(const Unit &unit);

}  // namespace iig
