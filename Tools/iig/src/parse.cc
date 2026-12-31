// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The .iig dialect is ordinary C++ whose keywords are attributes: KERNEL,
// LOCAL, TYPE(C::M), QUEUENAME(x) (OSObject.iig:59-110). Clang expands the
// macros and evaluates the #if __IIG sections, so the parser reads the AST and
// never re-implements either. Everything the emitters know comes from here.

#include "parse.hh"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "clang-c/Index.h"

namespace iig {
namespace {

std::string take(CXString s) {
	const char *c = clang_getCString(s);
	std::string out = c ? c : "";
	clang_disposeString(s);
	return out;
}

std::string lower(std::string s) {
	for (char &c : s) {
		if (c >= 'A' && c <= 'Z') {
			c = static_cast<char>(c - 'A' + 'a');
		}
	}
	return s;
}

bool isIigAttr(const std::string &a) {
	static const char *names[] = {
		"kernel", "native", "local", "localonly", "remote", "localhost",
		"invokereply", "reply", "portmakesend", "portcopysend", "target",
	};
	std::string head = lower(a.substr(0, a.find_first_of("(=")));
	for (const char *n : names) {
		if (head == n) {
			return true;
		}
	}
	return head == "type" || head == "extends" || head == "queuename" || head == "name";
}

// "extends=IODispatchQueue" and "extends(IODispatchQueue)" are the same fact;
// the .iig macros spell them with `=`, so accept both rather than pin one.
std::string attrValue(const std::string &a, const std::string &key) {
	const size_t k = key.size();
	if (a.size() > k && a.compare(0, k, key) == 0) {
		if (a[k] == '=') {
			return a.substr(k + 1);
		}
		if (a[k] == '(' && a.back() == ')') {
			return a.substr(k + 1, a.size() - k - 2);
		}
	}
	return std::string();
}

// The annotation string of an AnnotateAttr is its spelling. Its extent is not
// usable: an attribute that came from a macro expands to the rest of the file.
// The keyword is matched in lower case; the name in TYPE(C::M) keeps its own,
// since the generated code spells it.
std::string annotation(CXCursor attr) {
	std::string a = take(clang_getCursorSpelling(attr));
	const std::size_t value = std::min(a.find_first_of("(="), a.size());
	return lower(a.substr(0, value)) + a.substr(value);
}

std::vector<std::string> annotationsOf(CXCursor cursor, CXTranslationUnit tu) {
	std::vector<std::string> out;
	struct Collect {
		CXTranslationUnit tu;
		std::vector<std::string> *out;
	} state = { tu, &out };
	clang_visitChildren(
	    cursor,
	    [](CXCursor child, CXCursor, CXClientData data) {
		    auto *s = static_cast<Collect *>(data);
		    if (clang_getCursorKind(child) == CXCursor_AnnotateAttr) {
			    std::string a = annotation(child);
			    if (!a.empty()) {
				    s->out->push_back(a);
			    }
		    }
		    return CXChildVisit_Continue;
	    },
	    &state);
	return out;
}

// Every argument's own annotation, in declaration order.
std::vector<std::string> argAnnotations(CXCursor param, CXTranslationUnit tu) {
	std::vector<std::string> out;
	struct Collect {
		CXTranslationUnit tu;
		std::vector<std::string> *out;
	} state = { tu, &out };
	clang_visitChildren(
	    param,
	    [](CXCursor child, CXCursor, CXClientData data) {
		    auto *s = static_cast<Collect *>(data);
		    if (clang_getCursorKind(child) == CXCursor_AnnotateAttr) {
			    std::string a = annotation(child);
			    if (!a.empty()) {
				    s->out->push_back(a);
			    }
		    }
		    return CXChildVisit_Continue;
	    },
	    &state);
	return out;
}

std::string inner(const std::string &a) {
	size_t open = a.find('(');
	if (open == std::string::npos) {
		return "";
	}
	size_t close = a.rfind(')');
	if (close == std::string::npos || close <= open) {
		return "";
	}
	return a.substr(open + 1, close - open - 1);
}

std::string trim(const std::string &s) {
	size_t b = s.find_first_not_of(" \t\n");
	if (b == std::string::npos) {
		return "";
	}
	size_t e = s.find_last_not_of(" \t\n");
	return s.substr(b, e - b + 1);
}

std::string indentLines(const std::string &text, const std::string &pad) {
	std::string out;
	size_t start = 0;
	while (start <= text.size()) {
		size_t end = text.find('\n', start);
		if (end == std::string::npos) {
			end = text.size();
		}
		out += pad;
		out += text.substr(start, end - start);
		out += "\n";
		if (end == text.size()) {
			break;
		}
		start = end + 1;
	}
	return out;
}

struct Ctx {
	CXTranslationUnit tu;
	std::string path;
	Unit *unit;
	bool failed = false;
	std::string error;
};

bool fromMainFile(CXCursor cursor) {
	return clang_Location_isFromMainFile(clang_getCursorLocation(cursor)) != 0;
}

// A non-DriverKit header the input names while asking the kernel for it, in an
// #if KERNEL block or an @iig implementation body. That include is the input's
// way of saying the kernel already declares the class (OSObject.iig:31 names
// <libkern/c++/OSObject.h>; IOUserServer.iig's body names IOKit/IOUserServer.h),
// so only macros may be emitted for it. Scanned from the text: the compiler
// skips every such block with -D__IIG=1 and the AST never sees them.
void collectKernelIncludes(const std::string &text, bool kernelOnly,
    std::vector<std::string> &out) {
	std::vector<bool> outer;
	bool inKernel = !kernelOnly;
	std::string line;
	size_t start = 0;
	while (start <= text.size()) {
		size_t stop = text.find('\n', start);
		if (stop == std::string::npos) {
			stop = text.size();
		}
		std::string t = trim(text.substr(start, stop - start));
		start = stop + 1;
		if (!kernelOnly) {
			// An @iig implementation body is all kernel material.
		} else if (t.compare(0, 3, "#if") == 0) {
			outer.push_back(inKernel);
			inKernel = t.find("KERNEL") != std::string::npos &&
			    t.find('!') == std::string::npos;
			continue;
		} else if (t.compare(0, 4, "#els") == 0) {
			inKernel = !outer.empty() && !outer.back();
			continue;
		} else if (t.compare(0, 6, "#endif") == 0) {
			inKernel = !outer.empty() && outer.back();
			if (!outer.empty()) {
				outer.pop_back();
			}
			continue;
		}
		if (!inKernel || t.compare(0, 8, "#include") != 0) {
			continue;
		}
		size_t at = t.find_first_of("<\"");
		if (at == std::string::npos) {
			continue;
		}
		size_t end = t.find(t[at] == '<' ? '>' : '"', at + 1);
		if (end == std::string::npos) {
			continue;
		}
		std::string spelled = t.substr(at, end - at + 1);
		if (spelled.compare(1, 10, "DriverKit/") == 0) {
			continue;
		}
		if (std::find(out.begin(), out.end(), spelled) == out.end()) {
			out.push_back(spelled);
		}
	}
}

std::vector<std::string> kernelHeaderIncludes(const std::string &path) {
	std::vector<std::string> out;
	std::ifstream file(path);
	std::string text((std::istreambuf_iterator<char>(file)),
	    std::istreambuf_iterator<char>());
	collectKernelIncludes(text, true, out);
	return out;
}

// "a/b/DriverKit/OSObject.iig" -> "DriverKit/OSObject.iig": the last two
// components, so the header names its sibling include the way the input did.
std::string shortName(const std::string &path) {
	size_t last = path.find_last_of('/');
	std::string file = last == std::string::npos ? path : path.substr(last + 1);
	std::string dir = last == std::string::npos ? "" : path.substr(0, last);
	size_t prev = dir.find_last_of('/');
	std::string folder = prev == std::string::npos ? dir : dir.substr(prev + 1);
	if (folder.empty()) {
		return file;
	}
	return folder + "/" + file;
}

void addInclude(Ctx *ctx, const std::string &path) {
	if (path.size() < 4 || path.compare(path.size() - 4, 4, ".iig") != 0) {
		return;
	}
	std::string name = shortName(path);
	if (std::find(ctx->unit->includes.begin(), ctx->unit->includes.end(), name) !=
	    ctx->unit->includes.end()) {
		return;
	}
	ctx->unit->includes.push_back(name);
}

void addDefine(Ctx *ctx, CXCursor cursor) {
	// libclang's extent for a macro definition can cover just the name, so the
	// #define line is read from the source file the cursor points into.
	CXSourceLocation loc = clang_getCursorLocation(cursor);
	CXFile file = nullptr;
	unsigned line = 0;
	clang_getExpansionLocation(loc, &file, &line, nullptr, nullptr);
	if (!file || line == 0) {
		return;
	}
	std::ifstream in(take(clang_getFileName(file)));
	if (!in) {
		return;
	}
	std::string text;
	for (unsigned n = 1; n <= line && std::getline(in, text); n++) {
	}
	// A macro continued over several lines is one definition: join them the way
	// the preprocessor does, so OSObject.iig's DEFN and IMPL, which an
	// implementation file spells its methods with, reach the header whole.
	for (std::string next; !text.empty() && text.back() == '\\' && std::getline(in, next);) {
		text.pop_back();
		text = trim(text) + " " + trim(next);
	}
	size_t hash = text.find('#');
	if (hash == std::string::npos) {
		return;
	}
	std::istringstream words(text.substr(hash + 1));
	std::string define;
	std::string name;
	words >> define >> name;
	if (define != "define" || name.empty()) {
		return;
	}
	std::string value;
	std::getline(words, value);
	// The parameters of a function-like macro may hold spaces: they belong to
	// the name, not to the value.
	if (name.find('(') != std::string::npos && name.find(')') == std::string::npos) {
		size_t close = value.find(')');
		if (close == std::string::npos) {
			return;
		}
		name += value.substr(0, close + 1);
		value = value.substr(close + 1);
	}
	size_t comment = value.find("//");
	if (comment != std::string::npos) {
		value = value.substr(0, comment);
	}
	value = trim(value);
	if (value.empty()) {
		return;  // a guard, not a setting
	}
	// The IIG_* attribute macros and the guard of the block that defines them
	// (OSObject.iig:35) are what the tool parses with; a generated header never
	// names them again. So are the names those macros are spelled through
	// (`LOCALONLY IIG_LOCALONLY`, `KERNEL IIG_KERNEL`), which would otherwise
	// redefine KERNEL inside a kernel header.
	static const char *const vocabulary[] = {
		"TYPE", "TARGET", "REPLY", "REMOTE", "LOCAL", "LOCALHOST", "LOCALONLY",
		"KERNEL", "NATIVE", "INVOKEREPLY", "PORTMAKESEND", "PORTCOPYSEND",
		"QUEUENAME", "SERIALIZABLE", "EXTENDS",
	};
	for (const char *word : vocabulary) {
		if (name == word || name.rfind(std::string(word) + "(", 0) == 0) {
			return;
		}
	}
	if (name.rfind("IIG_", 0) == 0 || name == "__IIG_ATTRIBUTES_DEFINED__") {
		return;
	}
	ctx->unit->defines.emplace_back(name, value);
}

// /*! ... @iig implementation ... @iig end ... */ belongs to the declaration
// below it; the body between the marks is copied into the .iig.cpp verbatim.
void addImplBlocks(Ctx *, CXCursor cursor, std::vector<std::pair<unsigned, std::string>> &blocks) {
	std::string text = take(clang_Cursor_getRawCommentText(cursor));
	size_t pos = 0;
	while ((pos = text.find("@iig implementation", pos)) != std::string::npos) {
		size_t start = text.find('\n', pos);
		if (start == std::string::npos) {
			break;
		}
		start++;
		size_t end = text.find("@iig end", start);
		if (end == std::string::npos) {
			break;
		}
		std::string body = text.substr(start, end - start);
		while (!body.empty() && (body.back() == '\n' || body.back() == ' ' || body.back() == '\t')) {
			body.pop_back();
		}
		CXSourceLocation loc = clang_getCursorLocation(cursor);
		unsigned offset = 0;
		clang_getExpansionLocation(loc, nullptr, nullptr, nullptr, &offset);
		std::string block = trim(body) + "\n";
		bool seen = false;
		for (const auto &b : blocks) {
			if (b.second == block) {
				seen = true;
			}
		}
		if (!seen) {
			blocks.emplace_back(offset, block);
		}
		pos = end + 8;
	}
}

// allMethods: the class carries the KERNEL or NATIVE attribute, so every method
// in its declaration belongs to the interface, not only the ones spelled with an
// attribute. The kernel implements those without one under `_Impl` all the same
// (IOExtensiblePaniclog.cpp:149 Create_Impl from `static kern_return_t Create`,
// IOService.h `virtual kern_return_t SetName` -> IOUserServer.cpp:242).
void addMethod(Ctx *ctx, CXCursor cursor, std::vector<Method> &sink, bool allMethods) {
	std::vector<std::string> annots = annotationsOf(cursor, ctx->tu);
	bool interesting = allMethods;
	for (const std::string &a : annots) {
		if (isIigAttr(a)) {
			interesting = true;
		}
	}
	if (!interesting) {
		return;
	}

	Method m;
	m.name = take(clang_getCursorSpelling(cursor));
	CXType fn = clang_getCursorType(cursor);
	m.ret = take(clang_getTypeSpelling(clang_getResultType(fn)));
	m.isStatic = clang_CXXMethod_isStatic(cursor) != 0;
	m.isVirtual = clang_CXXMethod_isVirtual(cursor) != 0;
	m.isConst = clang_CXXMethod_isConst(cursor) != 0;
	m.isPure = clang_CXXMethod_isPureVirtual(cursor) != 0;
	std::vector<CXCursor> bases;
	{
		CXCursor *overridden = nullptr;
		unsigned count = 0;
		clang_getOverriddenCursors(cursor, &overridden, &count);
		m.isOverride = count != 0;
		for (unsigned i = 0; i < count; i++) {
			bases.push_back(overridden[i]);
		}
		clang_disposeOverriddenCursors(overridden);
	}
	m.deprecated = clang_getCursorAvailability(cursor) == CXAvailability_Deprecated;
	for (const std::string &a : annots) {
		m.opts.push_back(a);
		std::string t = attrValue(a, "type");
		if (!t.empty()) {
			m.typeTarget = t;
		}
	}
	// An override does not repeat its base's attributes, but they still govern
	// it: OSObject.iig:287 init()/free() LOCALONLY, IODispatchSource.iig:49
	// init() override (which IOService.iig:111 overrides again), and the
	// INVOKEREPLY overrides inheritOverrides() adds from peer inputs. Walk the
	// overridden chain clang already resolved through the includes.
	while (!bases.empty()) {
		CXCursor b = bases.back();
		bases.pop_back();
		for (const std::string &a : annotationsOf(b, ctx->tu)) {
			bool rpc = a == "localonly" || a == "local" || a == "invokereply" || a == "reply" ||
			    a == "remote" || a == "localhost";
			if (rpc && std::find(m.opts.begin(), m.opts.end(), a) == m.opts.end()) {
				m.opts.push_back(a);
			}
		}
		CXCursor *up = nullptr;
		unsigned un = 0;
		clang_getOverriddenCursors(b, &up, &un);
		for (unsigned i = 0; i < un; i++) {
			bases.push_back(up[i]);
		}
		clang_disposeOverriddenCursors(up);
	}

	int argc = clang_Cursor_getNumArguments(cursor);
	for (int i = 0; i < argc; i++) {
		CXCursor p = clang_Cursor_getArgument(cursor, static_cast<unsigned>(i));
		Arg a;
		a.type = take(clang_getTypeSpelling(clang_getCursorType(p)));
		a.name = take(clang_getCursorSpelling(p));
		// IOServiceName is `typedef char IOServiceName[128]`: the spelled type
		// carries no `[`, so the marshalling cast has to ask the canonical one
		// whether the parameter is an array.
		std::string canon = take(clang_getTypeSpelling(clang_getCanonicalType(clang_getCursorType(p))));
		a.isArray = !canon.empty() && canon.back() == ']';
		// libclang spells an array parameter with the dimension on the type
		// ("const char[1024]"). C++ wants it on the name, so move it there.
		if (!a.name.empty() && !a.type.empty() && a.type.back() == ']') {
			size_t open = a.type.rfind('[');
			if (open != std::string::npos) {
				a.name += a.type.substr(open);
				a.type.erase(open);
				while (!a.type.empty() && a.type.back() == ' ')
					a.type.pop_back();
			}
		}
		std::vector<std::string> pa = argAnnotations(p, ctx->tu);
		// A pointer-to-const element (`IOMemoryDescriptor *const
		// withDescriptors[32]`) decays to `IOMemoryDescriptor **`: the qualifier
		// is not part of the parameter's type once the array decays, and the
		// kernel spells the parameter that way (IOUserServer.cpp:801).
		// IOServiceName and the other scalar arrays keep the typedef spelling,
		// which is what their _Impl takes.
		if (a.isArray && a.type.size() > 6 && a.type.compare(a.type.size() - 5, 5, "const") == 0 &&
		    a.type[a.type.size() - 6] == '*') {
			a.type.erase(a.type.size() - 5);
			a.type += "*";
			// The decayed pointer is the whole parameter: the dimension the
			// .iig wrote is not part of the kernel's signature either.
			size_t bracket = a.name.rfind('[');
			if (bracket != std::string::npos) {
				a.name.erase(bracket);
			}
		}
		// A scalar array decays to a pointer to its element, so the marshalled
		// word is cast to that pointer, not to a pointer to the array
		// (`(const IODispatchQueueName *)` is `const char (*)[256]`).
		if (a.isArray && (a.type.empty() || a.type.back() != '*')) {
			std::string elem = canon;
			size_t bracket = elem.rfind('[');
			if (bracket != std::string::npos) {
				elem.erase(bracket);
			}
			while (!elem.empty() && elem.back() == ' ') {
				elem.pop_back();
			}
			if (!elem.empty()) {
				a.castType = elem + " *";
			}
		}
		for (const std::string &s : pa) {
			if (isIigAttr(s)) {
				a.annot = s;
			}
		}
		m.args.push_back(a);
	}
	// IOService.iig declares a method on both sides of `#if KERNEL`
	// (CreatePropertyMatchingDictionary) and both reach the AST; one
	// declaration is enough for the macros and the .iig.cpp.
	for (const Method &have : sink) {
		if (have.name != m.name || have.args.size() != m.args.size()) {
			continue;
		}
		bool same = true;
		for (size_t i = 0; i < have.args.size(); i++) {
			if (have.args[i].type != m.args[i].type) {
				same = false;
			}
		}
		if (same) {
			return;
		}
	}
	sink.push_back(m);
}

// The direct base of a class, from the tokens between ':' and '{' of its own
// declaration: "public IOService", "public IORegistryEntry, public IOServicePM".
// Anything the dialect cannot express stops the run rather than being guessed.
std::string baseOf(CXCursor cursor, CXTranslationUnit tu) {
	CXSourceRange range = clang_getCursorExtent(cursor);
	CXToken *tokens = nullptr;
	unsigned count = 0;
	clang_tokenize(tu, range, &tokens, &count);
	std::string base;
	bool afterColon = false;
	int nested = 0;
	int bases = 0;
	for (unsigned i = 0; i < count; i++) {
		std::string tok = take(clang_getTokenSpelling(tu, tokens[i]));
		if (!afterColon) {
			if (tok == ":") {
				afterColon = true;
			}
			continue;
		}
		if (tok == "{" && nested == 0) {
			break;
		}
		if (tok == "<") {
			nested++;
		} else if (tok == ">") {
			nested--;
		} else if (tok == "," && nested == 0) {
			bases++;
			continue;
		}
		if (nested == 0 && (tok == "public" || tok == "private" || tok == "protected" ||
		    tok == "virtual")) {
			continue;
		}
		if (bases == 0) {
			base += (base.empty() ? "" : " ") + tok;
		}
	}
	clang_disposeTokens(tu, tokens, count);
	return base;
}

// The tokens of a declaration the input spells itself, comments dropped and a
// preprocessor directive inside the range skipped: a comment would comment out
// the rest of the line and the directive (IOUserClient.iig:405 puts
// IO_USER_CLIENT_METHOD_ARGUMENTS_CURRENT_VERSION inside an enum) is already
// carried by the unit's defines.
std::string declText(CXTranslationUnit tu, CXCursor cursor) {
	CXSourceRange range = clang_getCursorExtent(cursor);
	CXToken *tokens = nullptr;
	unsigned count = 0;
	clang_tokenize(tu, range, &tokens, &count);
	std::string text;
	unsigned skipLine = 0;
	for (unsigned i = 0; i < count; i++) {
		CXSourceLocation loc = clang_getTokenLocation(tu, tokens[i]);
		CXFile file = nullptr;
		unsigned line = 0;
		unsigned column = 0;
		unsigned offset = 0;
		clang_getExpansionLocation(loc, &file, &line, &column, &offset);
		if (skipLine != 0 && line == skipLine) {
			continue;
		}
		skipLine = 0;
		if (clang_getTokenKind(tokens[i]) == CXToken_Comment) {
			continue;
		}
		std::string tok = take(clang_getTokenSpelling(tu, tokens[i]));
		if (tok == "#") {
			skipLine = line;
			continue;
		}
		text += (text.empty() ? "" : " ") + tok;
	}
	clang_disposeTokens(tu, tokens, count);
	return text;
}

void visitTopLevel(Ctx *ctx, CXCursor cursor, std::vector<std::pair<unsigned, std::string>> &blocks) {
	if (!fromMainFile(cursor)) {
		return;
	}
	CXCursorKind kind = clang_getCursorKind(cursor);
	if (kind == CXCursor_InclusionDirective) {
		CXFile file = clang_getIncludedFile(cursor);
		if (file) {
			addInclude(ctx, take(clang_getFileName(file)));
		}
		return;
	}
	if (kind == CXCursor_MacroDefinition) {
		addDefine(ctx, cursor);
		return;
	}
	if (kind == CXCursor_TypedefDecl || kind == CXCursor_EnumDecl ||
	    kind == CXCursor_VarDecl) {
		// The .iig's own typedefs, enums and constants: the generated header
		// must spell them again or method signatures do not resolve
		// (IODispatchQueue.iig:37-42, consumed at IODispatchQueue.h:501).
		std::string text = declText(ctx->tu, cursor);
		if (!text.empty()) {
			ctx->unit->decls.push_back(text + ";");
		}
		return;
	}
	addImplBlocks(ctx, cursor, blocks);

	if (kind == CXCursor_ClassDecl || kind == CXCursor_StructDecl) {
		if (!clang_isCursorDefinition(cursor)) {
			// A name the input only mentions (OSContainer, OSData...):
			// declared, not defined here.
			std::string name = take(clang_getCursorSpelling(cursor));
			if (!name.empty()) {
				ctx->unit->forwardTypes.push_back(
				    std::string(kind == CXCursor_StructDecl ? "struct " : "class ") + name);
			}
			return;
		}
		std::vector<std::string> annots = annotationsOf(cursor, ctx->tu);
		Class c;
		c.name = take(clang_getCursorSpelling(cursor));
		c.base = baseOf(cursor, ctx->tu);
		bool iigClass = false;
		std::string extendsTarget;
		for (const std::string &a : annots) {
			if (a == "kernel") {
				c.kernel = true;
				iigClass = true;
			}
			if (a == "native") {
				c.native = true;
				iigClass = true;
			}
			// class EXTENDS (IODispatchQueue) IODispatchQueuePrivate: the block
			// adds kernel-side methods to a class declared earlier in the same
			// input, and the kernel implements them as members of that class
			// (IOUserServer.cpp:2388 IODispatchQueue::SetPort_Impl,
			// IODataQueueDispatchSourceShared.h:63).
			std::string e = attrValue(a, "extends");
			if (!e.empty()) {
				extendsTarget = e;
			}
		}
		struct Collect {
			Ctx *ctx;
			Class *c;
			bool all;
		} state = { ctx, &c, iigClass || !extendsTarget.empty() };
		clang_visitChildren(
		    cursor,
		    [](CXCursor child, CXCursor, CXClientData data) {
			    auto *s = static_cast<Collect *>(data);
			    CXCursorKind k = clang_getCursorKind(child);
			    if (k == CXCursor_CXXMethod || k == CXCursor_ConversionFunction) {
				    addMethod(s->ctx, child, s->c->methods, s->all);
			    }
			    return CXChildVisit_Continue;
		    },
		    &state);
		if (!extendsTarget.empty()) {
			// Extension blocks are not a class of their own: their methods are
			// members of the class named in EXTENDS. Annotation values arrive
			// lowered, so the match ignores case. A target declared later in
			// the same input would not be found; none is.
			for (Class &have : ctx->unit->classes) {
				if (lower(have.name) == lower(extendsTarget)) {
					for (const Method &m : c.methods) {
						have.methods.push_back(m);
					}
					return;
				}
			}
		}
		if (!iigClass && c.methods.empty()) {
			// A plain aggregate the input defines (IOMemoryDescriptor.iig:70
			// IOAddressSegment, IOUserClient.iig:104 IOUserClientMethodArguments):
			// its own method signatures and the kernel's headers use it, so the
			// header spells it again.
			if (kind == CXCursor_StructDecl || kind == CXCursor_UnionDecl) {
				std::string text = declText(ctx->tu, cursor);
				if (!text.empty()) {
					ctx->unit->decls.push_back(text + ";");
				}
			}
			return;
		}
		ctx->unit->classes.push_back(c);
		return;
	}

	if (kind == CXCursor_FunctionDecl) {
		// Free functions are collected after the classes exist: their
		// EXTENDS(C) names the class they belong to.
		return;
	}
}

// Free functions carry one EXTENDS(C) annotation and belong to that class.
void collectFunctions(Ctx *ctx) {
	struct Collect {
		Ctx *ctx;
	} state = { ctx };
	clang_visitChildren(
	    clang_getTranslationUnitCursor(ctx->tu),
	    [](CXCursor child, CXCursor, CXClientData data) {
		    auto *s = static_cast<Collect *>(data);
		    if (!fromMainFile(child) || clang_getCursorKind(child) != CXCursor_FunctionDecl) {
			    return CXChildVisit_Continue;
		    }
		    std::vector<std::string> annots = annotationsOf(child, s->ctx->tu);
		    for (const std::string &a : annots) {
			    if (a.compare(0, 8, "extends(") != 0) {
				    continue;
			    }
			    std::string target = inner(a);
			    for (Class &c : s->ctx->unit->classes) {
				    if (c.name == target) {
					    addMethod(s->ctx, child, c.functions, false);
					    break;
				    }
			    }
		    }
		    return CXChildVisit_Continue;
	    },
	    &state);
}

bool hasOpt(const Method &m, const char *opt) {
	for (const std::string &o : m.opts) {
		if (o == opt) {
			return true;
		}
	}
	return false;
}

// Method name -> the rpc annotation the class declares for it.
using RpcMap = std::map<std::string, std::string>;

RpcMap rpcOfClass(CXTranslationUnit tu, const std::string &className) {
	RpcMap out;
	struct Walk {
		CXTranslationUnit tu;
		const std::string *name;
		RpcMap *out;
	};
	Walk w = { tu, &className, &out };
	clang_visitChildren(
	    clang_getTranslationUnitCursor(tu),
	    [](CXCursor c, CXCursor, CXClientData data) {
		    auto *s = static_cast<Walk *>(data);
		    if (clang_getCursorKind(c) != CXCursor_ClassDecl ||
		        lower(take(clang_getCursorSpelling(c))) != lower(*s->name)) {
			    return CXChildVisit_Recurse;
		    }
		    clang_visitChildren(
		        c,
		        [](CXCursor m, CXCursor, CXClientData d) {
			        auto *st = static_cast<Walk *>(d);
			        if (clang_getCursorKind(m) != CXCursor_CXXMethod) {
				        return CXChildVisit_Continue;
			        }
			        std::string rpc;
			        for (const std::string &a : annotationsOf(m, st->tu)) {
				        if (a == "invokereply") {
					        rpc = "invokereply";
				        } else if (a == "reply" && rpc.empty()) {
					        rpc = "reply";
				        }
			        }
			        if (!rpc.empty()) {
				        (*st->out)[lower(take(clang_getCursorSpelling(m)))] = rpc;
			        }
			        return CXChildVisit_Continue;
		        },
		        s);
		    return CXChildVisit_Continue;
	    },
	    &w);
	return out;
}

// The `#if !__IIG` branch is the kernel-side spelling of the same header, and
// the generated header stands in for it: OSObject.iig:127 says `typedef
// OSObject OSContainer` there, while the __IIG branch only forward-declares the
// class, and the typedef itself sits behind `#if KERNEL`. Parsing the input a
// second time with __IIG off and KERNEL on collects those typedefs.
void collectKernelTypedefs(const std::string &path, const std::vector<std::string> &args,
    std::vector<std::string> &out) {
	std::vector<std::string> keep;
	bool haveKernel = false;
	for (const std::string &a : args) {
		if (a.compare(0, 7, "-D__IIG") == 0) {
			continue;
		}
		if (a.compare(0, 9, "-DKERNEL") == 0) {
			haveKernel = true;
		}
		keep.push_back(a);
	}
	if (!haveKernel) {
		keep.push_back("-DKERNEL=1");
	}
	std::vector<const char *> argv;
	for (const std::string &a : keep) {
		argv.push_back(a.c_str());
	}
	CXIndex index = clang_createIndex(1, 0);
	CXTranslationUnit tu = nullptr;
	CXErrorCode rc = clang_parseTranslationUnit2(index, path.c_str(), argv.data(),
	    static_cast<int>(argv.size()), nullptr, 0, 0, &tu);
	if (rc != CXError_Success || !tu) {
		clang_disposeIndex(index);
		return;
	}
	struct Collect {
		CXTranslationUnit tu;
		std::vector<std::string> *out;
	};
	Collect c = { tu, &out };
	clang_visitChildren(
	    clang_getTranslationUnitCursor(tu),
	    [](CXCursor cur, CXCursor, CXClientData data) {
		    auto *s = static_cast<Collect *>(data);
		    if (clang_getCursorKind(cur) != CXCursor_TypedefDecl ||
		        !clang_Location_isFromMainFile(clang_getCursorLocation(cur))) {
			    return CXChildVisit_Continue;
		    }
		    std::string name = take(clang_getCursorSpelling(cur));
		    // The kernel branch spells types the input has not declared yet
		    // (OSObject.iig:127 typedefs OSObject, which only exists outside
		    // KERNEL), so clang recovers with `int`. The source text is the
		    // spelling the header needs.
		    std::string text = declText(s->tu, cur);
		    if (!name.empty() && !text.empty()) {
			    s->out->push_back(text + ";");
		    }
		    return CXChildVisit_Continue;
	    },
	    &c);
	clang_disposeTranslationUnit(tu);
	clang_disposeIndex(index);
}

// An override of a method declared INVOKEREPLY (or REPLY) inherits that fact:
// the kernel defines the subclass's M_Impl with the IORPC too
// (IODataQueueDispatchSourceShared.h:63, IOUserServer.cpp:1660, :2057), though
// the override in the input says only LOCAL. The base declaration is usually in
// another input (IODispatchSource.iig:63), so the peer `<Base>.iig` beside the
// input is parsed for it.
void inheritOverrides(Unit &unit, const std::string &dir, const std::vector<std::string> &args) {
	for (Class &c : unit.classes) {
		if (c.base.empty()) {
			continue;
		}
		bool need = false;
		for (const Method &m : c.methods) {
			if (!hasOpt(m, "invokereply") && !hasOpt(m, "reply")) {
				need = true;
			}
		}
		if (!need) {
			continue;
		}
		RpcMap rpc;
		Class *base = nullptr;
		for (Class &b : unit.classes) {
			if (lower(b.name) == lower(c.base)) {
				base = &b;
			}
		}
		if (base) {
			for (const Method &m : base->methods) {
				if (hasOpt(m, "invokereply")) {
					rpc[lower(m.name)] = "invokereply";
				} else if (hasOpt(m, "reply")) {
					rpc[lower(m.name)] = "reply";
				}
			}
		} else {
			std::string peer = dir + "/" + c.base + ".iig";
			if (access(peer.c_str(), R_OK) != 0) {
				continue;
			}
			std::vector<const char *> argv;
			for (const std::string &a : args) {
				argv.push_back(a.c_str());
			}
			CXIndex index = clang_createIndex(1, 0);
			CXTranslationUnit tu = nullptr;
			CXErrorCode rc = clang_parseTranslationUnit2(index, peer.c_str(), argv.data(),
			    static_cast<int>(argv.size()), nullptr, 0, 0, &tu);
			if (rc == CXError_Success && tu) {
				rpc = rpcOfClass(tu, c.base);
				clang_disposeTranslationUnit(tu);
			}
			clang_disposeIndex(index);
		}
		for (Method &m : c.methods) {
			if (hasOpt(m, "invokereply") || hasOpt(m, "reply")) {
				continue;
			}
			auto it = rpc.find(lower(m.name));
			if (it != rpc.end()) {
				m.opts.push_back(it->second);
			}
		}
	}
}

// Whether the class has a method of this name that is a message, here or in an
// included input. Only those get the _ID a TYPE() is written as.
bool hasMessage(CXTranslationUnit tu, const std::string &className, const std::string &name) {
	struct Search {
		CXTranslationUnit tu;
		const std::string &className;
		const std::string &name;
		bool found;
	} search = { tu, className, name, false };
	clang_visitChildren(
	    clang_getTranslationUnitCursor(tu),
	    [](CXCursor cursor, CXCursor parent, CXClientData data) {
		    auto *s = static_cast<Search *>(data);
		    CXCursorKind kind = clang_getCursorKind(cursor);
		    if (kind == CXCursor_ClassDecl || kind == CXCursor_StructDecl) {
			    // What EXTENDS() a class adds its methods to it.
			    std::string of = take(clang_getCursorSpelling(cursor));
			    for (const std::string &a : annotationsOf(cursor, s->tu)) {
				    std::string extended = attrValue(a, "extends");
				    of = extended.empty() ? of : extended;
			    }
			    return of == s->className ? CXChildVisit_Recurse : CXChildVisit_Continue;
		    }
		    if (kind != CXCursor_CXXMethod || clang_getCursorKind(parent) == CXCursor_TranslationUnit ||
		        take(clang_getCursorSpelling(cursor)) != s->name) {
			    return CXChildVisit_Continue;
		    }
		    std::vector<std::string> annots = annotationsOf(cursor, s->tu);
		    s->found = std::find(annots.begin(), annots.end(), "localonly") == annots.end();
		    return s->found ? CXChildVisit_Break : CXChildVisit_Continue;
	    },
	    &search);
	return search.found;
}

// A TYPE() that names nothing would give a message id no class answers.
std::string unknownTarget(CXTranslationUnit tu, const Unit &unit) {
	for (const Class &c : unit.classes) {
		for (const Method &m : c.methods) {
			if (m.typeTarget.empty()) {
				continue;
			}
			size_t sep = m.typeTarget.find("::");
			bool local = sep == std::string::npos;
			if (!hasMessage(tu, local ? c.name : m.typeTarget.substr(0, sep),
			        local ? m.typeTarget : m.typeTarget.substr(sep + 2))) {
				return c.name + "::" + m.name + ": TYPE(" + m.typeTarget + ") names no message";
			}
		}
	}
	return "";
}

}  // namespace

bool parse(const std::string &path, const std::string &framework,
    const std::vector<std::string> &clangArgs, Unit &unit, std::string &error) {
	unit = Unit();
	size_t slash = path.find_last_of('/');
	std::string file = slash == std::string::npos ? path : path.substr(slash + 1);
	std::string dir = slash == std::string::npos ? "." : path.substr(0, slash);
	unit.stem = file.substr(0, file.size() >= 4 ? file.size() - 4 : 0);
	unit.framework = framework;
	unit.source = framework + "/" + file;

	std::vector<std::string> args;
	bool haveIIG = false;
	bool haveLang = false;
	for (const std::string &a : clangArgs) {
		if (a.compare(0, 2, "-D") == 0 && a.find("__IIG") != std::string::npos) {
			haveIIG = true;
		}
		if (a.compare(0, 2, "-x") == 0 || a.compare(0, 5, "-std=") == 0) {
			haveLang = true;
		}
		args.push_back(a);
	}
	if (!haveIIG) {
		args.push_back("-D__IIG=1");
	}
	if (!haveLang) {
		args.emplace_back("-x");
		args.emplace_back("c++");
	}
	// The input is parsed from its own directory, so a peer .iig or a plain
	// header beside it resolves without the caller having to pass -I.
	args.push_back("-I" + dir);

	std::vector<const char *> argv;
	argv.reserve(args.size());
	for (const std::string &a : args) {
		argv.push_back(a.c_str());
	}

	CXIndex index = clang_createIndex(1 /* excludeDeclsFromPCH */, 0 /* diagnostics */);
	CXTranslationUnit tu = nullptr;
	CXErrorCode rc = clang_parseTranslationUnit2(index, path.c_str(), argv.data(),
	    static_cast<int>(argv.size()), nullptr, 0, CXTranslationUnit_DetailedPreprocessingRecord, &tu);
	if (rc != CXError_Success || !tu) {
		error = "cannot parse " + path + " (clang error " + std::to_string(static_cast<int>(rc)) + ")";
		clang_disposeIndex(index);
		return false;
	}

	unsigned ndiag = clang_getNumDiagnostics(tu);
	for (unsigned i = 0; i < ndiag; i++) {
		CXDiagnostic diag = clang_getDiagnostic(tu, i);
		if (clang_getDiagnosticSeverity(diag) >= CXDiagnostic_Error) {
			if (error.empty()) {
				error = "clang: " + take(clang_formatDiagnostic(diag,
				    clang_defaultDiagnosticDisplayOptions()));
			}
		}
		clang_disposeDiagnostic(diag);
	}
	if (!error.empty()) {
		clang_disposeTranslationUnit(tu);
		clang_disposeIndex(index);
		return false;
	}

	Ctx ctx;
	ctx.tu = tu;
	ctx.path = path;
	ctx.unit = &unit;

	std::vector<std::pair<unsigned, std::string>> blocks;
	struct TopLevel {
		Ctx *ctx;
		std::vector<std::pair<unsigned, std::string>> *blocks;
	} top = { &ctx, &blocks };
	clang_visitChildren(
	    clang_getTranslationUnitCursor(tu),
	    [](CXCursor child, CXCursor, CXClientData data) {
		    auto *pair = static_cast<TopLevel *>(data);
		    visitTopLevel(pair->ctx, child, *pair->blocks);
		    return CXChildVisit_Continue;
	    },
	    &top);

	if (ctx.failed) {
		error = ctx.error;
		clang_disposeTranslationUnit(tu);
		clang_disposeIndex(index);
		return false;
	}

	error = unknownTarget(tu, unit);
	if (!error.empty()) {
		clang_disposeTranslationUnit(tu);
		clang_disposeIndex(index);
		return false;
	}

	collectFunctions(&ctx);
	for (auto &block : blocks) {
		unit.implBlocks.push_back(block.second);
	}
	// The kernel already declares the class when the input includes its own
	// header (outside DriverKit/, inside #if KERNEL or an @iig implementation
	// body: OSObject.iig:31, IOUserServer.iig). Such a class gets macros only;
	// every other class needs the body emitted here, whatever its KERNEL
	// attribute says (IODispatchQueue is `class NATIVE KERNEL IODispatchQueue`
	// yet only IOKit/IOUserServer.h:112 forward-declares it).
	unit.kernelIncludes = kernelHeaderIncludes(path);
	for (const std::string &body : unit.implBlocks) {
		collectKernelIncludes(body, false, unit.kernelIncludes);
	}
	for (Class &c : unit.classes) {
		c.owned = !unit.kernelIncludes.empty();
	}
	collectKernelTypedefs(path, args, unit.kernelTypedefs);
	inheritOverrides(unit, dir, args);

	clang_disposeTranslationUnit(tu);
	clang_disposeIndex(index);
	return true;
}

Class *Unit::find(const std::string &name) {
	for (Class &c : classes) {
		if (c.name == name) {
			return &c;
		}
	}
	return nullptr;
}

std::string dump(const Unit &unit) {
	std::string out;
	out += "# SPDX-License-Identifier: BSD-2-Clause\n";
	out += "# Copyright (c) 2026 The GRAPHYX Authors\n";
	out += "# Generated by Tools/iig from " + unit.source + ". Do not edit.\n";
	out += "unit " + unit.stem + "\n";
	out += "framework " + unit.framework + "\n";
	for (const std::string &i : unit.includes) {
		out += "include " + i + "\n";
	}
	for (const std::string &t : unit.forwardTypes) {
		out += "forward " + t + "\n";
	}
	for (const auto &d : unit.defines) {
		out += "define " + d.first + " " + d.second + "\n";
	}
	for (const std::string &d : unit.kernelTypedefs) {
		out += "kernel-typedef " + d + "\n";
	}
	for (const std::string &b : unit.implBlocks) {
		out += "impl-block\n" + indentLines(b, "  ");
	}
	for (const Class &c : unit.classes) {
		out += "class " + c.name + " base=" + c.base + " kernel=" + (c.kernel ? "1" : "0") +
		    " native=" + (c.native ? "1" : "0") + " owned=" + (c.owned ? "1" : "0") + "\n";
		auto method = [&out](const Method &m, const char *kind) {
			out += "  " + std::string(kind) + " " + m.name + " ret=" + m.ret +
			    " static=" + (m.isStatic ? "1" : "0") + " virtual=" + (m.isVirtual ? "1" : "0") +
			    " const=" + (m.isConst ? "1" : "0") + " override=" + (m.isOverride ? "1" : "0") +
			    (m.isPure ? " pure=1" : "") + " args=" + std::to_string(m.args.size());
			for (const std::string &o : m.opts) {
				out += " " + o;
			}
			out += "\n";
			for (const Arg &a : m.args) {
				out += "    arg " + a.type + (a.name.empty() ? "" : " " + a.name) +
				    (a.annot.empty() ? "" : " " + a.annot) + "\n";
			}
		};
		for (const Method &m : c.methods) {
			method(m, "method");
		}
		for (const Method &m : c.functions) {
			method(m, "function");
		}
	}
	return out;
}

}  // namespace iig
