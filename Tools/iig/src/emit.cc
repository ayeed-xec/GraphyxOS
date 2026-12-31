// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors

// The two emitters. Both are single passes over the model in input order: the
// same model always gives the same bytes (Docs/spec/iig.md, Determinism).

#include "emit.hh"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace iig {
namespace {

std::string upper(const std::string &s)
{
    std::string out = s;
    for (char &c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

// The kernel's own headers and .cpp files spell these as trailing _Impl, and
// C_M_Args is the parameter list with names, exactly as the macro at
// IOUserServer.cpp:263 expands it.
std::string argsList(const Method &m)
{
    std::string out;
    for (size_t i = 0; i < m.args.size(); i++) {
        if (i) {
            out += ", ";
        }
        out += m.args[i].type;
        if (!m.args[i].name.empty()) {
            out += " " + m.args[i].name;
        }
    }
    return out;
}

// An array parameter decays to a pointer, so its marshalled word is cast to
// the element type with a pointer qualifier rather than to an array. A spelled
// array (`const char name[128]`) says so itself; a typedef to one
// (`IOServiceName`) only says so in its canonical type.
std::string castTo(const Arg &a)
{
    if (!a.castType.empty()) {
        return "(" + a.castType + ")";
    }
    std::string type = a.type;
    bool array = a.isArray || (!a.name.empty() && a.name.back() == ']');
    if (array && !type.empty() && type.back() != '*') {
        type += " *";
    }
    return "(" + type + ")";
}

std::string guardFor(const Unit &unit)
{
    return "_IIG_" + upper(unit.stem) + "_H";
}

bool hasOption(const Method &m, const char *name)
{
    for (const std::string &o : m.opts) {
        if (o == name) {
            return true;
        }
    }
    return false;
}

// LOCALONLY: the kernel .cpp implements the method under its own name and no
// message ever carries it (IOUserServer.cpp:2422 IODispatchQueue::OnQueue,
// :2074 IOService::CreatePropertyMatchingDictionary), so it gets no _Impl, no
// _Invoke, no message ID and no Dispatch case. Overloads that differ only in
// argument types (IOService.iig:1087/:1121) stay distinct C++ overloads.
bool localOnly(const Method &m)
{
    return hasOption(m, "localonly");
}

// A class that a kext declares in its own header, such as IOHIDDevice. xnu
// implements the LOCALONLY methods of its own classes, so those are declared in
// the kernel; the LOCALONLY methods of a family are the driver extension's side
// alone. The family's class has functions of the same names, and a second
// declaration makes its calls ambiguous (IOHIDDevice::getReport takes an
// IOHIDCompletion * where the interface takes an OSAction *).
bool familyClass(const Unit &unit, const Class &c)
{
    return c.owned && unit.framework != "DriverKit";
}

// The TYPE methods that get a CreateAction<M>: in xnu those the kernel answers,
// in a family all of them (AppleUserHIDDevice.cpp:687 CreateAction_CompleteReport).
bool hasActionFactory(const Unit &unit, const Class &c, const Method &m)
{
    return c.owned && !m.typeTarget.empty() && (hasOption(m, "kernel") || familyClass(unit, c));
}

// The message id of a method's TYPE(C::M); TYPE(M) means the same class.
std::string typeID(const Class &c, const Method &m)
{
    std::size_t sep = m.typeTarget.find("::");
    if (sep == std::string::npos) {
        return c.name + "_" + m.typeTarget + "_ID";
    }
    return m.typeTarget.substr(0, sep) + "_" + m.typeTarget.substr(sep + 2) + "_ID";
}

// INVOKEREPLY is what puts the IORPC in front of the kernel's M_Impl: the base
// declaration carries it (IODispatchSource.iig:63 CheckForWork) and the kernel
// defines M_Impl(const IORPC rpc, ...) for the classes that answer it
// (IODataQueueDispatchSourceShared.h:63, IOUserServer.cpp:1660, :2057). A LOCAL
// method without it takes only the interface's parameters
// (IOUserServer.cpp:263 Start_Impl, :1449 SetEnable_Impl), so the flag is not
// the same thing as LOCAL. An override does not repeat the annotation and its
// base is usually declared in another input, so only the annotated method itself
// is known here; that is stated in Docs/spec/iig.md.
bool takesRpc(const Method &m)
{
    return hasOption(m, "invokereply");
}

// The public name takes the rpc for REPLY too (IOUserServer.cpp:1712
// InterruptOccurred(rpc, ...)), while its _Impl does not (IOUserServer.cpp:1719
// InterruptOccurred_Impl(OSAction *, uint64_t, uint64_t)).
bool declTakesRpc(const Method &m)
{
    return takesRpc(m) || hasOption(m, "reply");
}

std::string constSuffix(const Method &m)
{
    return m.isConst ? " const" : "";
}

// The _Impl parameter list: INVOKEREPLY prefixes the kernel's rpc argument.
std::string implArgs(const Method &m)
{
    std::string list = argsList(m);
    if (!takesRpc(m)) {
        return list;
    }
    return list.empty() ? "const IORPC rpc" : "const IORPC rpc, " + list;
}

// The declared parameter list on the kernel side, which takes the rpc for a
// REPLY method as well as an INVOKEREPLY one.
std::string declArgs(const Method &m)
{
    std::string list = argsList(m);
    if (!declTakesRpc(m)) {
        return list;
    }
    return list.empty() ? "const IORPC rpc" : "const IORPC rpc, " + list;
}

// The parameter name without an array suffix: parse.cc keeps `[32]` in the
// name so declarations read `IOAddressSegment segments[32]`; a call site must
// pass `segments`, not `segments[32]`.
std::string argName(const Arg &a)
{
    std::string n = a.name;
    std::size_t lb = n.find('[');
    if (lb != std::string::npos) {
        n = n.substr(0, lb);
    }
    while (!n.empty() && n.back() == ' ') {
        n.pop_back();
    }
    return n;
}

// The arguments a public wrapper or dispatch passes to M_Impl: the rpc first
// when _Impl takes it, then the interface's parameters under their names.
std::string forwardArgs(const Method &m)
{
    std::string out;
    if (takesRpc(m)) {
        out += "rpc";
    }
    for (std::size_t i = 0; i < m.args.size(); i++) {
        if (i || takesRpc(m)) {
            out += ", ";
        }
        std::string n = argName(m.args[i]);
        out += n.empty() ? ("arg" + std::to_string(i)) : n;
    }
    return out;
}

bool hasTargetArg(const Method &m)
{
    for (const Arg &a : m.args) {
        if (a.annot == "target") {
            return true;
        }
    }
    return false;
}

// A parameter's type as a bare type-id: an array parameter decays to a
// pointer, as castTo() spells for the marshalled word.
std::string paramType(const Arg &a)
{
    if (!a.castType.empty()) {
        return a.castType;
    }
    bool array = a.isArray || (!a.name.empty() && a.name.back() == ']');
    if (array && (a.type.empty() || a.type.back() != '*')) {
        return a.type + " *";
    }
    return a.type;
}

// The function-pointer parameter of the target-function _Invoke overload:
// Ret (*name)(OSMetaClassBase *, [const IORPC,] Args...).
std::string handlerDecl(const Method &m, const std::string &name)
{
    std::string t = m.ret + " (*" + name + ")(";
    bool first = true;
    auto sep = [&]() {
        if (!first) {
            t += ", ";
        }
        first = false;
    };
    if (!m.isStatic) {
        sep();
        t += "OSMetaClassBase *";
    }
    if (takesRpc(m)) {
        sep();
        t += "const IORPC";
    }
    for (const Arg &a : m.args) {
        sep();
        t += paramType(a);
    }
    t += ")";
    return t;
}

// A static method with LOCAL is implemented under its plain name by the
// kernel's own .cpp (OSAction::Create, IOUserServer.cpp:1337); the generated
// caller-side forwarder takes the _Call suffix instead.
bool staticLocal(const Method &m)
{
    return m.isStatic && hasOption(m, "local");
}

// A safe default for a generated body: the unsupported IOReturn for a
// kern_return_t, the zero value of the type otherwise.
std::string defaultResult(const std::string &ret)
{
    if (ret == "kern_return_t" || ret == "IOReturn") {
        return "kIOReturnUnsupported";
    }
    return "{}";
}

// A class the input gives no base is the root of the hierarchy,
// OSMetaClassBase (OSObject.iig:259, visible to the generator only). The
// kernel declares its Dispatch itself (OSMetaClass.h:929) and defines it
// (IOUserServer.cpp:2431), so the generator declares and defines none: a
// second definition would be a duplicate, and one that passes the message up
// would have nowhere to pass it but itself.
bool isRoot(const Class &c)
{
    return c.base.empty();
}

// init and free are declared by every kernel header that declares the class
// (OSObject.h init/free, IOService.h:758/:768), so pasting them again into
// that class body is a redeclaration.
bool isCtorOrFree(const Method &m)
{
    return m.name == "init" || m.name == "free";
}

// The header that declares a class of another unit: the one the input includes
// under that class's name, whose framework need not be this unit's
// (PCIDriverKit's IOPCIDevice.iig derives from <DriverKit/IOService.iig>), or
// this framework's own when the input names none.
std::string headerFor(const Unit &unit, const std::string &name)
{
    const std::string leaf = name + ".iig";
    for (const std::string &inc : unit.includes) {
        size_t slash = inc.rfind('/');
        if (slash != std::string::npos && inc.compare(slash + 1, std::string::npos, leaf) == 0) {
            return inc.substr(0, slash + 1) + name + ".h";
        }
    }
    return unit.framework + "/" + name + ".h";
}

// A base class the unit does not declare itself lives in its own header
// (IODataQueueDispatchSource.iig:267 names IODispatchSource but never includes
// it); the kernel half needs it complete before the body.
std::vector<std::string> baseIncludes(const Unit &unit)
{
    std::vector<std::string> out;
    for (const Class &c : unit.classes) {
        std::string base = c.base;
        size_t lt = base.find('<');
        if (lt != std::string::npos) {
            base = base.substr(0, lt);
        }
        if (base.empty() || base == c.name) {
            continue;
        }
        bool declaredHere = false;
        for (const Class &d : unit.classes) {
            if (d.name == base) {
                declaredHere = true;
            }
        }
        if (declaredHere) {
            continue;
        }
        std::string inc = "<" + headerFor(unit, base) + ">";
        if (std::find(out.begin(), out.end(), inc) == out.end()) {
            out.push_back(inc);
        }
    }
    return out;
}

// The classes this unit declares, plus the ones its methods name: a forward
// declaration each, so the header compiles before its peers.
std::vector<std::string> forwardDecls(const Unit &unit)
{
    std::vector<std::string> names;
    for (const Class &c : unit.classes) {
        names.push_back(c.name);
        std::string base = c.base;
        size_t lt = base.find('<');
        if (lt != std::string::npos) {
            base = base.substr(0, lt);
        }
        bool have = false;
        for (const std::string &n : names) {
            if (n == base) {
                have = true;
            }
        }
        if (!base.empty() && !have && base != c.name) {
            names.push_back(base);
        }
    }
    return names;
}

void emitIDs(std::string &out, const Unit &unit)
{
    out += "// Message IDs are ours (ADR-61): 64-bit FNV-1a of the signature,\n";
    out += "// behind this one hook so a later stage can substitute Apple's table.\n";
    out += "#ifndef _IIG_MESSAGE_ID_H\n";
    out += "#define _IIG_MESSAGE_ID_H\n\n";
    out += "namespace iig {\n\n";
    out += "inline constexpr uint64_t message_id(const char * signature)\n";
    out += "{\n";
    out += "\tuint64_t hash = 0xcbf29ce484222325ULL;\n";
    out += "\tfor (; *signature; signature++) {\n";
    out += "\t\thash ^= (uint64_t)(unsigned char) *signature;\n";
    out += "\t\thash *= 0x100000001b3ULL;\n";
    out += "\t}\n";
    out += "\treturn hash;\n";
    out += "}\n\n";
    out += "}  // namespace iig\n\n";
    out += "#endif /* _IIG_MESSAGE_ID_H */\n\n";

    for (const Class &c : unit.classes) {
        for (const Method &m : c.methods) {
            if (localOnly(m)) {
                continue;
            }
            out += "inline constexpr uint64_t " + c.name + "_" + m.name +
                   "_ID = iig::message_id(\"" + c.name + "::" + m.name + "\");\n";
        }
        // No <C>_Instantiate_ID: IOKit/IOUserServer.h:56 already #defines
        // OSObject_Instantiate_ID, and a second definition cannot coexist.
    }
    out += "\n";
}

void emitArgsAndMessages(std::string &out, const Unit &unit)
{
    std::vector<std::string> emitted;
    for (const Class &c : unit.classes) {
        for (const Method &m : c.methods) {
            if (localOnly(m)) {
                continue;
            }
            std::string macro = c.name + "_" + m.name + "_Args";
            // IOService.iig declares a method on both sides of `#if KERNEL`
            // (CreatePropertyMatchingDictionary, :1087/:1121); the second
            // identical macro would be a redefinition.
            if (std::find(emitted.begin(), emitted.end(), macro) != emitted.end()) {
                continue;
            }
            emitted.push_back(macro);
            out += "#define " + macro + " " + argsList(m) + "\n\n";

            // One 8-byte slot per argument, in declaration order
            // (Docs/spec/iig.md, Impl layout).
            size_t n = m.args.size();
            if (n) {
                out += "#pragma pack(4)\n";
                out += "struct " + c.name + "_" + m.name + "_Msg_Content {\n";
                out += "\tIORPCMessage __hdr;\n";
                out += "\tuint64_t __args[" + std::to_string(n) + "];\n";
                out += "};\n";
                out += "#pragma pack()\n";
                out += "struct " + c.name + "_" + m.name + "_Msg {\n";
                out += "\tIORPCMessageMach mach;\n";
                out += "\t" + c.name + "_" + m.name + "_Msg_Content content;\n";
                out += "};\n";
                out += "#pragma pack(4)\n";
                out += "struct " + c.name + "_" + m.name + "_Rpl_Content {\n";
                out += "\tIORPCMessage __hdr;\n";
                out += "\tkern_return_t __result;\n";
                out += "\tuint32_t __pad;\n";
                out += "\tuint64_t __args[" + std::to_string(n) + "];\n";
                out += "};\n";
                out += "#pragma pack()\n";
                out += "struct " + c.name + "_" + m.name + "_Rpl {\n";
                out += "\tIORPCMessageMach mach;\n";
                out += "\t" + c.name + "_" + m.name + "_Rpl_Content content;\n";
                out += "};\n\n";
            }
        }
    }
}

void emitMethodsMacro(std::string &out, const Unit &unit, const Class &c, const char *name,
                      bool kernelHalf)
{
    out += "#define " + c.name + "_" + name;
    // Every class body pastes this macro where
    // OSDeclareDefaultStructorsWithDispatch ends in `protected:`
    // (OSMetaClass.h:1856); the kernel .cpp calls those methods through a
    // pointer (IOUserServer.cpp:3503 object->Dispatch), so the paste opens
    // public and hands the class back to protected for what follows.
    out += " \\\npublic:";
    bool any = false;
    for (const Method &m : c.methods) {
        if (kernelHalf) {
            if (localOnly(m)) {
                // Declared by C_Methods, which the same class body pastes: a
                // LOCALONLY method has no _Impl and no message (the kernel .cpp
                // implements it under its own name, IOUserServer.cpp:2422,
                // :2074), so C_Methods is its only declaration.
                continue;
            }
            // _Impl is what the kernel .cpp defines and Dispatch calls, under
            // the parameters it spells out (IOUserServer.cpp:242 SetName_Impl,
            // :272 UpdateReport_Impl, IOExtensiblePaniclog.cpp:149): a macro
            // argument list would be a different signature. Non-virtual on
            // purpose: it is not a dext override point. A LOCAL method takes the
            // kernel's rpc first (IODataQueueDispatchSourceShared.h:63).
            if (c.owned) {
                // The kernel class is concrete for its own subclasses even when
                // the .iig spells a base method `= 0` (OSObject.iig:299
                // SetDispatchQueue KERNEL = 0): declaring its _Impl pure would
                // make OSArray, OSSymbol and every other kernel class abstract.
                out += " \\\n\t" + std::string(m.isStatic ? "static " : "") + m.ret + " " + m.name +
                       "_Impl(" + implArgs(m) + ");";
            }
            else if (m.isStatic) {
                // A static factory has no object to dispatch on; the wrapper
                // below calls it without one, so it must be static.
                out += " \\\n\tstatic " + m.ret + " " + m.name + "_Impl(" + implArgs(m) + ");";
            }
            else {
                // Kept concrete: the generated class body's
                // OSDefineMetaClassAndStructors allocates the class, so a pure
                // _Impl would make it abstract. The .iig.cpp gives it a
                // default body; a dext subclass still overrides it virtually.
                out += " \\\n\tvirtual " + m.ret + " " + m.name + "_Impl(" + implArgs(m) + ")" +
                       (m.isOverride ? " APPLE_KEXT_OVERRIDE;" : ";");
            }
            if (!(c.owned && m.isPure)) {
                out += " \\\n\tkern_return_t " + m.name + "_Invoke(const IORPC rpc);";
            }
            // The target-function form Dispatch uses when a runtime
            // override table supplies the handler. A TARGET method gets it
            // with and without the metaclass the caller matched (Apple's
            // DriverKit headers declare both).
            int variants = hasTargetArg(m) ? 2 : 1;
            for (int v = 0; v < variants; v++) {
                out += " \\\n\tkern_return_t " + m.name + "_Invoke(const IORPC rpc, " +
                       (m.isStatic ? std::string() : std::string("OSMetaClassBase * target, ")) +
                       handlerDecl(m, "func") + (v ? ", const OSMetaClass * metaClass" : "") + ");";
            }
        }
        else {
            if (c.owned && isCtorOrFree(m)) {
                // The kernel's own header declares init and free in the class
                // body already (IOService.h:758, :768): a second declaration
                // there is a redeclaration, not an overload.
                continue;
            }
            if (familyClass(unit, c) && localOnly(m)) {
                continue;
            }
            // The kernel .cpp defines these out-of-line under their own names
            // (IOService::Start, IODispatchQueue::OnQueue) and calls them from
            // inside the class, so the class body needs the declaration whether
            // the body is ours (emitKernelClassBody) or the kernel's.
            // The dispatch entry of a REPLY method returns the send status,
            // not the _Impl's result (DriverKit/IOInterruptDispatchSource.h in
            // the SDK: `kern_return_t InterruptOccurred(IORPC rpc, ...)` next
            // to `void InterruptOccurred_Impl(...)`), so a source-side void
            // becomes kern_return_t here.
            std::string rpcRet = declTakesRpc(m) ? "kern_return_t" : m.ret;
            if (m.isStatic) {
                out += " \\\n\tstatic " + rpcRet + " " + m.name + "(" + declArgs(m) + ")" +
                       constSuffix(m) + ";";
                if (!localOnly(m) && staticLocal(m)) {
                    out += " \\\n\tstatic " + rpcRet + " " + m.name + "_Call(" + argsList(m) + ")" +
                           constSuffix(m) + ";";
                }
            }
            else {
                // An override says so: the class bodies this is pasted into
                // mark their other overrides (OSMetaClass.h:1851 getMetaClass,
                // IOService.h:758 init), and a class that marks some but not
                // all is -Winconsistent-missing-override, which the kernel
                // build makes an error.
                out += " \\\n\tvirtual " + rpcRet + " " + m.name + "(" + declArgs(m) + ")" +
                       constSuffix(m) + (m.isOverride ? " APPLE_KEXT_OVERRIDE" : "") + ";";
                if (!localOnly(m) && !isCtorOrFree(m)) {
                    // The overload the kernel's own methods call as
                    // M(args, SUPERDISPATCH) to run the base implementation.
                    out += " \\\n\t" + rpcRet + " " + m.name + "(" + argsList(m) +
                           (m.args.empty() ? "" : ", ") + "OSDispatchMethod supermethod)" +
                           constSuffix(m) + ";";
                }
            }
        }
        any = true;
    }
    if (kernelHalf && !isRoot(c)) {
        // The class body pastes this macro; Dispatch is defined by the
        // .iig.cpp and overrides the base's (OSMetaClass.h:929 for OSObject).
        out += " \\\n\tvirtual kern_return_t Dispatch(const IORPC rpc) APPLE_KEXT_OVERRIDE;";
        // SUPERDISPATCH is &super::_Dispatch (OSMetaClass.h:1838): a static
        // thunk taking the object, since a kext calling a base's M(args,
        // SUPERDISPATCH) has an OSDispatchMethod, not a member pointer.
        out += " \\\n\tstatic kern_return_t _Dispatch(" + c.name + " * self, const IORPC rpc);";
        any = true;
    }
    if (!kernelHalf && c.owned) {
        // Apple generates one factory per TYPE method on a kernel class
        // (OSAction.h:55-66: "CreateAction{name of method with type
        // attribute}", `kern_return_t CreateActionX(size_t referenceSize,
        // OSAction **action)`), which is what the kernel calls at
        // IOUserServer.cpp:6592 CreateActionKernelCompletion.
        for (const Method &m : c.methods) {
            if (!hasActionFactory(unit, c, m)) {
                continue;
            }
            out += " \\\n\tkern_return_t CreateAction" + m.name +
                   "(size_t referenceSize, OSAction ** action);";
            any = true;
        }
    }
    if (c.owned) {
        out += " \\\nprotected:";
        any = true;
    }
    if (!any) {
        out += " \\\n\t";
    }
    out += "\n\n";
}

void emitKernelClassBody(std::string &out, const Class &c)
{
    out += "class " + c.name + (c.base.empty() ? std::string() : " : public " + c.base) + "\n";
    out += "{\n";
    // WithDispatch pastes C_Methods and C_KernelMethods into the class
    // (OSMetaClass.h:1834) and gives MetaClass its Dispatch override, which
    // the .iig.cpp defines for every non-root class.
    out += "\tOSDeclareDefaultStructorsWithDispatch(" + c.name + ");\n\n";
    out += "public:\n\n";
    // The kernel's own implementation blocks spell the base as super
    // (IODataQueueDispatchSourceShared.h:37, :272).
    out +=
        "\ttypedef " + (c.base.empty() ? std::string("OSMetaClassBase") : c.base) + " super;\n\n";
    // The kernel's .cpp owns the struct's layout (IOUserServer.cpp:195). Each
    // class has its own `ivars`, and the kernel means the class's own struct
    // by that name at every level (IOUserServer.cpp:1434 IODispatchSource,
    // :1559 IOInterruptDispatchSource), so a derived class hides its base's
    // member on purpose and says so to -Wshadow-field.
    out += "public:\n";
    out += "#pragma clang diagnostic push\n";
    out += "#pragma clang diagnostic ignored \"-Wshadow-field\"\n";
    out += "\t" + c.name + "_IVars * ivars;\n";
    out += "#pragma clang diagnostic pop\n";
    out += "};\n\n";
}

void emitUserClassBody(std::string &out, const Class &c)
{
    out += "class " + c.name + (c.base.empty() ? std::string() : " : public " + c.base) + "\n";
    out += "{\n";
    out += "\tOSDeclareDefaultStructorsWithDispatch(" + c.name + ");\n\n";
    out += "public:\n\n";
    // The dext side sees the interface as the .iig declares it: the rpc argument
    // is a kernel-side fact (C_KernelMethods), not part of a dext override.
    for (const Method &m : c.methods) {
        if (m.isStatic) {
            out += "\tstatic " + m.ret + " " + m.name + "(" + argsList(m) + ")" + constSuffix(m) +
                   ";\n\n";
        }
        else {
            out += "\tvirtual " + m.ret + " " + m.name + "(" + argsList(m) + ")" + constSuffix(m) +
                   ";\n\n";
        }
    }
    out += "};\n\n";
}

void emitClassDescription(std::string &out, const Class &c)
{
    out += "#if !defined(KERNEL)\n";
    out += "struct OSClassDescription_" + c.name + "_t {\n";
    out += "\tOSClassDescription base;\n";
    out += "\tuint64_t methodOptions[" + std::to_string(c.methods.size()) + "];\n";
    out += "};\n";
    out += "inline OSClassDescription_" + c.name + "_t OSClassDescription_" + c.name + " = {\n";
    out += "\t{\n";
    out += "\t\t.descriptionSize = sizeof(OSClassDescription_" + c.name + "_t),\n";
    out += "\t\t.name = \"" + c.name + "\",\n";
    out += "\t\t.superName = \"" + c.base + "\",\n";
    out += "\t\t.methodOptionsSize = 2 * sizeof(uint64_t) * " + std::to_string(c.methods.size()) +
           ",\n";
    out += "\t},\n";
    for (const Method &m : c.methods) {
        uint64_t opts = 0;
        for (const std::string &o : m.opts) {
            if (o == "local") {
                opts |= 1ULL << 0;
            }
            else if (o == "localonly") {
                opts |= 1ULL << 1;
            }
            else if (o == "remote") {
                opts |= 1ULL << 2;
            }
            else if (o == "localhost") {
                opts |= 1ULL << 3;
            }
        }
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%llxULL", (unsigned long long)opts);
        out += "\t" + std::string(buf) + ",  // " + m.name + "\n";
    }
    out += "};\n";
    out += "#endif /* !defined(KERNEL) */\n\n";
}

void emitOSActionSubclasses(std::string &out, const Unit &unit)
{
    bool any = false;
    for (const Class &c : unit.classes) {
        for (const Method &m : c.methods) {
            if (m.typeTarget.empty()) {
                continue;
            }
            if (!any) {
                out += "// One OSAction subclass per TYPE(C::M) action method: the type\n";
                out += "// the kernel matches with OSTypeID(OSAction).\n";
                any = true;
            }
            std::string sub = "OSAction_" + c.name + "_" + m.name;
            out += "class " + sub + " : public OSAction\n";
            out += "{\n";
            out += "\tOSDeclareDefaultStructors(" + sub + ");\n";
            out += "};\n\n";
        }
    }
}

// The name a typedef declares: the identifier before an array suffix
// (`typedef char IODispatchQueueName[256];`) or the closing semicolon.
std::string typedefName(const std::string &d)
{
    std::string s = d;
    while (!s.empty() && (s.back() == ';' || s.back() == ' ')) {
        s.pop_back();
    }
    if (!s.empty() && s.back() == ']') {
        std::size_t lb = s.rfind('[');
        if (lb != std::string::npos) {
            s = s.substr(0, lb);
        }
        while (!s.empty() && s.back() == ' ') {
            s.pop_back();
        }
    }
    std::size_t sep = s.find_last_of(" \t*");
    return sep == std::string::npos ? s : s.substr(sep + 1);
}

// Dispatch: match the exact ID, pass anything else up (IOUserServer.cpp:3159).
void emitDispatch(std::string &out, const Class &c)
{
    out += "kern_return_t\n";
    out += c.name + "::Dispatch(\n";
    out += "\tconst IORPC rpc)\n";
    out += "{\n";
    if (c.methods.empty()) {
        out += "\treturn " + c.base + "::Dispatch(rpc);\n";
    }
    else {
        size_t remote = 0;
        for (const Method &m : c.methods) {
            if (!localOnly(m) && !(c.owned && m.isPure)) {
                remote++;
            }
        }
        if (remote == 0) {
            out += "\treturn " + c.base + "::Dispatch(rpc);\n";
        }
        else {
            // The kernel hands the request over already converted
            // (IOUserServer.cpp:3152-3157); IORPCMessageFromMach is the
            // !KERNEL spelling of the same step.
            out += "\tIORPCMessage * msg = rpc.kernelContent;\n";
            out += "\tif (!msg) {\n";
            out += "\t\treturn kIOReturnIPCError;\n";
            out += "\t}\n\n";
            out += "\tswitch (msg->msgid) {\n";
            for (const Method &m : c.methods) {
                if (localOnly(m) || (c.owned && m.isPure)) {
                    continue;
                }
                out += "\tcase " + c.name + "_" + m.name + "_ID:\n";
                out += "\t\treturn " + m.name + "_Invoke(rpc);\n";
            }
            out += "\t}\n\n";
            out += "\treturn " + c.base + "::Dispatch(rpc);\n";
        }
    }
    out += "}\n\n";
}

} // namespace

std::string emitHeader(const Unit &unit)
{
    std::string out;
    out += "// SPDX-License-Identifier: BSD-2-Clause\n";
    out += "// Copyright (c) 2026 The GRAPHYX Authors\n\n";
    out += "/* Generated by Tools/iig from " + unit.source + ". Do not edit. */\n";
    out += "#ifndef " + guardFor(unit) + "\n";
    out += "#define " + guardFor(unit) + "\n\n";

    out += "#include <stdint.h>\n";
    out += "#include <stddef.h>\n";
    out += "#include <DriverKit/IOReturn.h>\n";
    out += "#include <DriverKit/IORPC.h>\n";
    for (const std::string &inc : unit.includes) {
        std::string name = inc;
        if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".iig") == 0) {
            name = name.substr(0, name.size() - 4) + ".h";
        }
        out += "#include <" + name + ">\n";
    }
    for (const std::string &inc : baseIncludes(unit)) {
        out += "#include " + inc + "\n";
    }
    out += "\n";

    // Forward declarations come before the input's own decls: a typedef names a
    // class before the header defines it (OSObject.iig:50 `typedef OSObject *
    // OSObjectPtr`, OSObject.h:10).
    // The input's kernel-side typedefs stand in place of the class: the kernel
    // branch says `typedef OSObject OSContainer` (OSObject.iig:127), so a
    // `class OSContainer;` beside it would contradict the kernel header.
    std::vector<std::string> kdefs;
    std::vector<std::string> knames;
    for (const std::string &d : unit.kernelTypedefs) {
        std::string name = typedefName(d);
        bool have = false;
        for (const std::string &e : unit.decls) {
            if (e == d) {
                have = true;
            }
        }
        for (const std::string &n : knames) {
            if (n == name) {
                have = true;
            }
        }
        if (!have && !name.empty()) {
            knames.push_back(name);
            kdefs.push_back(d);
        }
    }

    std::vector<std::string> fwd = forwardDecls(unit);
    std::vector<std::string> kfwd;
    for (const std::string &name : fwd) {
        bool kernelType = false;
        for (const std::string &n : knames) {
            if (n == name) {
                kernelType = true;
            }
        }
        if (!kernelType) {
            out += "class " + name + ";\n";
        }
    }
    if (!fwd.empty()) {
        out += "\n";
    }

    // The input's #defines first: an enum in the input may be spelled with one
    // (IOUserClient.iig:71 kIOUserClientMethodArgumentsCurrentVersion).
    for (const auto &d : unit.defines) {
        out += "#define " + d.first + " " + d.second + "\n";
    }
    if (!unit.defines.empty()) {
        out += "\n";
    }

    // The input's own typedefs, enums and constants, before anything uses them.
    for (const std::string &d : unit.decls) {
        out += d + "\n";
    }
    if (!unit.decls.empty()) {
        out += "\n";
    }

    emitIDs(out, unit);

    // Names the input only declares (`struct OSActionWaitToken;`,
    // OSAction.iig:36) keep their own spelling, and are skipped if a class
    // above already declared them.
    for (const std::string &d : unit.forwardTypes) {
        std::string bare = d.substr(d.find(' ') + 1);
        bool have = false;
        for (const std::string &n : fwd) {
            if (n == bare) {
                have = true;
            }
        }
        if (have) {
            continue;
        }
        bool kernelType = false;
        for (const std::string &k : knames) {
            if (k == bare) {
                kernelType = true;
            }
        }
        if (kernelType) {
            bool listed = false;
            for (const std::string &k : kfwd) {
                if (k == bare) {
                    listed = true;
                }
            }
            if (!listed) {
                kfwd.push_back(bare);
            }
        }
        else {
            out += d + ";\n";
        }
        fwd.push_back(bare);
    }
    // The input's kernel-side typedefs stand in for the class they name
    // (OSObject.iig:127 `typedef OSObject OSContainer`), so the kernel gets the
    // typedef and the user-space branch keeps the declaration it replaces.
    if (!kdefs.empty()) {
        out += "#if KERNEL\n";
        for (const std::string &d : kdefs) {
            out += d + "\n";
        }
        if (!kfwd.empty()) {
            out += "#else\n";
            for (const std::string &n : kfwd) {
                out += "class " + n + ";\n";
            }
        }
        out += "#endif\n\n";
    }
    for (const std::string &n : forwardDecls(unit)) {
        bool kernelType = false;
        for (const std::string &k : knames) {
            if (k == n) {
                kernelType = true;
            }
        }
        if (!kernelType) {
            out += "class " + n + ";\n";
        }
    }
    if (!fwd.empty()) {
        out += "\n";
    }

    emitArgsAndMessages(out, unit);

    out += "#if KERNEL\n\n";
    for (const Class &c : unit.classes) {
        emitMethodsMacro(out, unit, c, "Methods", false);
        emitMethodsMacro(out, unit, c, "KernelMethods", true);
    }
    // The kernel's own class body pastes those macros, so it must be included
    // after them; the include is guarded, so the reverse order works too
    // (libkern/c++/OSObject.h:40 includes this file back).
    out += "#include <libkern/c++/OSObject.h>\n";
    for (const std::string &inc : unit.kernelIncludes) {
        if (inc == "<libkern/c++/OSObject.h>") {
            continue;
        }
        out += "#include " + inc + "\n";
    }
    out += "\n";
    bool haveIVars = false;
    for (const Class &c : unit.classes) {
        if (!c.owned) {
            out += "struct " + c.name + "_IVars;\n";
            haveIVars = true;
        }
    }
    if (haveIVars) {
        out += "\n";
    }
    for (const Class &c : unit.classes) {
        if (!c.owned) {
            emitKernelClassBody(out, c);
        }
    }
    emitOSActionSubclasses(out, unit);
    out += "#else\n\n";
    for (const Class &c : unit.classes) {
        emitUserClassBody(out, c);
    }
    for (const Class &c : unit.classes) {
        emitClassDescription(out, c);
    }
    emitOSActionSubclasses(out, unit);
    out += "#endif /* KERNEL */\n\n";
    out += "#endif /* " + guardFor(unit) + " */\n";
    return out;
}

std::string emitImpl(const Unit &unit)
{
    std::string out;
    out += "// SPDX-License-Identifier: BSD-2-Clause\n";
    out += "// Copyright (c) 2026 The GRAPHYX Authors\n\n";
    out += "/* Generated by Tools/iig from " + unit.source + ". Do not edit. */\n\n";
    out += "#include <" + unit.framework + "/" + unit.stem + ".h>\n\n";
    out += "#if KERNEL\n\n";
    // IORPCMessageFromMach is kernel-side in IOKit/IORPC.h:201; DriverKit's
    // IORPC.h declares it only when !KERNEL (DriverKit/IORPC.h:196).
    out += "#include <IOKit/IORPC.h>\n\n";

    for (const std::string &block : unit.implBlocks) {
        out += block;
        if (block.back() != '\n') {
            out += "\n";
        }
    }
    if (!unit.implBlocks.empty()) {
        out += "\n";
    }

    for (const Class &c : unit.classes) {
        if (!c.owned) {
            out += "OSDefineMetaClassAndStructors(" + c.name + ", " + c.base + ")\n\n";
        }
        for (const Method &m : c.methods) {
            if (m.typeTarget.empty()) {
                continue;
            }
            out += "OSDefineMetaClassAndStructors(OSAction_" + c.name + "_" + m.name +
                   ", OSAction)\n\n";
        }

        if (!isRoot(c)) {
            emitDispatch(out, c);
            // SUPERDISPATCH names &super::_Dispatch; qualify the call so a
            // derived class's override does not dispatch back into itself.
            out += "kern_return_t\n";
            out += c.name + "::_Dispatch(\n";
            out += "\t" + c.name + " * self, const IORPC rpc)\n";
            out += "{\n";
            out += "\treturn self->" + c.name + "::Dispatch(rpc);\n";
            out += "}\n\n";
        }

        // Every class body declares MetaClass::Dispatch through
        // OSDeclareDefaultStructorsWithDispatch (OSMetaClass.h:1830); the
        // metaclass's vtable needs the override defined.
        if (!isRoot(c)) {
            out += "kern_return_t\n";
            out += c.name + "::MetaClass::Dispatch(\n";
            out += "\tconst IORPC rpc)\n";
            out += "{\n";
            out += "\treturn OSMetaClassBase::Dispatch(rpc);\n";
            out += "}\n\n";
        }

        for (const Method &m : c.methods) {
            if (localOnly(m)) {
                continue;
            }
            size_t n = m.args.size();
            if (!(c.owned && m.isPure)) {
                out += "kern_return_t\n";
                out += c.name + "::" + m.name + "_Invoke(\n";
                out += "\tconst IORPC rpc)\n";
                out += "{\n";
                if (n) {
                    out += "\t" + c.name + "_" + m.name + "_Msg * request =\n";
                    out += "\t    (typeof(request)) rpc.message;\n";
                    out += "\t" + c.name + "_" + m.name + "_Rpl * reply =\n";
                    out += "\t    (typeof(reply)) rpc.reply;\n\n";
                    out += "\t";
                    if (m.ret != "void") {
                        out += m.ret + " result = ";
                    }
                    out += m.name + "_Impl(";
                    if (takesRpc(m)) {
                        out += "rpc";
                    }
                    for (size_t i = 0; i < n; i++) {
                        if (i || takesRpc(m)) {
                            out += ", ";
                        }
                        out += castTo(m.args[i]) + " request->content.__args[" + std::to_string(i) +
                               "]";
                    }
                    out += ");\n\n";
                    if (m.ret != "void") {
                        out += "\treply->content.__result = result;\n";
                    }
                }
                else if (m.ret == "void") {
                    out += "\t" + m.name + "_Impl(" + (takesRpc(m) ? "rpc" : "") + ");\n";
                }
                else {
                    out += "\treturn " + m.name + "_Impl(" + (takesRpc(m) ? "rpc" : "") + ");\n";
                }
                out += "\treturn kIOReturnSuccess;\n";
                out += "}\n\n";
            }

            // The target-function form: Dispatch calls it with the object
            // the message arrived on (target) and the handler function.
            int variants = hasTargetArg(m) ? 2 : 1;
            for (int v = 0; v < variants; v++) {
                out += "kern_return_t\n";
                out += c.name + "::" + m.name + "_Invoke(\n";
                out += "\tconst IORPC rpc, ";
                if (!m.isStatic) {
                    out += "OSMetaClassBase * target, ";
                }
                out += handlerDecl(m, "func");
                if (v) {
                    out += ", const OSMetaClass * metaClass";
                }
                out += ")\n";
                out += "{\n";
                if (v) {
                    out += "\t(void) metaClass;\n";
                }
                if (n) {
                    out += "\t" + c.name + "_" + m.name + "_Msg * request =\n";
                    out += "\t    (typeof(request)) rpc.message;\n";
                    out += "\t" + c.name + "_" + m.name + "_Rpl * reply =\n";
                    out += "\t    (typeof(reply)) rpc.reply;\n\n";
                    out += "\t";
                    if (m.ret != "void") {
                        out += m.ret + " result = ";
                    }
                    std::string callArgs;
                    if (!m.isStatic) {
                        callArgs += "target";
                        if (takesRpc(m)) {
                            callArgs += ", rpc";
                        }
                    }
                    else if (takesRpc(m)) {
                        callArgs += "rpc";
                    }
                    for (size_t i = 0; i < m.args.size(); i++) {
                        if (!callArgs.empty()) {
                            callArgs += ", ";
                        }
                        callArgs += castTo(m.args[i]) + " request->content.__args[" +
                                    std::to_string(i) + "]";
                    }
                    out += "func(" + callArgs + ");\n\n";
                    if (m.ret != "void") {
                        out += "\treply->content.__result = result;\n";
                    }
                    out += "\treturn kIOReturnSuccess;\n";
                }
                else if (m.ret == "void") {
                    out += "\tfunc(";
                    if (!m.isStatic) {
                        out += "target";
                        if (takesRpc(m)) {
                            out += ", rpc";
                        }
                    }
                    else if (takesRpc(m)) {
                        out += "rpc";
                    }
                    out += ");\n";
                    out += "\treturn kIOReturnSuccess;\n";
                }
                else {
                    out += "\treturn func(";
                    if (!m.isStatic) {
                        out += "target";
                        if (takesRpc(m)) {
                            out += ", rpc";
                        }
                    }
                    else if (takesRpc(m)) {
                        out += "rpc";
                    }
                    out += ");\n";
                }
                out += "}\n\n";
            }
        }

        // The public name is what the kernel's own code calls
        // (IOUserServer.cpp:343 UpdateReport, :181 Start) and what a kext
        // overrides, so it needs a kernel-side definition: forward to the
        // _Impl the kernel .cpp provides (Docs/spec/iig.md, rule 15). A LOCAL
        // or REPLY method's _Impl takes no rpc of its own, so the wrapper
        // drops the one the declaration carries.
        for (const Method &m : c.methods) {
            if (localOnly(m) || m.isStatic) {
                continue;
            }
            std::string rpcRet = declTakesRpc(m) ? "kern_return_t" : m.ret;
            out += "\n" + rpcRet + "\n";
            out += c.name + "::" + m.name + "(\n";
            out += "\t" + declArgs(m) + ")" + constSuffix(m) + "\n";
            out += "{\n";
            if (c.owned && m.isPure) {
                // A base method a kernel class declares without an _Impl of
                // its own (OSObject.iig:299 SetDispatchQueue): the concrete
                // subclasses override it, and the base definition only keeps
                // the kernel class's vtable complete.
                if (rpcRet != "void") {
                    out += "\treturn " + defaultResult(rpcRet) + ";\n";
                }
                out += "}\n\n";
                continue;
            }
            // A const method forwards through the non-const _Impl the kernel
            // defines; the cast is the kernel's own convention for that.
            std::string call =
                (m.isConst ? "const_cast<" + c.name + " *>(this)->" : std::string()) + m.name +
                "_Impl(" + forwardArgs(m) + ");";
            if (rpcRet == "void") {
                out += "\t" + call + "\n";
            }
            else if (m.ret == "void") {
                // A REPLY keeps kern_return_t on the public name for its send
                // status while the _Impl returns void.
                out += "\t" + call + "\n";
                out += "\treturn kIOReturnSuccess;\n";
            }
            else {
                out += "\treturn " + call + "\n";
            }
            out += "}\n\n";
        }

        // Static factories: the public wrapper forwards to the static _Impl.
        // A LOCAL one is defined under its plain name by the kernel's own
        // .cpp (OSAction::Create, IOUserServer.cpp:1337), so its forwarder
        // carries the _Call suffix instead.
        for (const Method &m : c.methods) {
            if (localOnly(m) || !m.isStatic || (c.owned && m.isPure)) {
                continue;
            }
            std::string rpcRet = declTakesRpc(m) ? "kern_return_t" : m.ret;
            std::string wname = staticLocal(m) ? m.name + "_Call" : m.name;
            std::string call = m.name + "_Impl(" + forwardArgs(m) + ");";
            out += "\n" + rpcRet + "\n";
            out += c.name + "::" + wname + "(\n";
            out += "\t" + argsList(m) + ")" + constSuffix(m) + "\n";
            out += "{\n";
            if (rpcRet == "void") {
                out += "\t" + call + "\n";
            }
            else if (m.ret == "void") {
                out += "\t" + call + "\n";
                out += "\treturn kIOReturnSuccess;\n";
            }
            else {
                out += "\treturn " + call + "\n";
            }
            out += "}\n\n";
        }

        // The overload kernel code calls as M(args, SUPERDISPATCH): with a
        // null supermethod it runs this class's _Impl, otherwise it builds
        // the message and passes it to the base's Dispatch thunk.
        for (const Method &m : c.methods) {
            if (localOnly(m) || m.isStatic || isCtorOrFree(m)) {
                continue;
            }
            std::string rpcRet = declTakesRpc(m) ? "kern_return_t" : m.ret;
            std::string call =
                (m.isConst ? "const_cast<" + c.name + " *>(this)->" : std::string()) + m.name +
                "_Impl(" + forwardArgs(m) + ");";
            out += "\n" + rpcRet + "\n";
            out += c.name + "::" + m.name + "(\n";
            out += "\t" + argsList(m) + (m.args.empty() ? "" : ", ") +
                   "OSDispatchMethod supermethod)" + constSuffix(m) + "\n";
            out += "{\n";
            if (c.owned && m.isPure) {
                if (rpcRet != "void") {
                    out += "\treturn " + defaultResult(rpcRet) + ";\n";
                }
                out += "}\n\n";
                continue;
            }
            size_t n = m.args.size();
            if (n) {
                out += "\t" + c.name + "_" + m.name + "_Msg request = {};\n";
                out += "\t" + c.name + "_" + m.name + "_Rpl reply = {};\n\n";
                out += "\trequest.content.__hdr.msgid = " + c.name + "_" + m.name + "_ID;\n";
                for (size_t i = 0; i < n; i++) {
                    std::string an = argName(m.args[i]);
                    if (an.empty()) {
                        an = "arg" + std::to_string(i);
                    }
                    out += "\trequest.content.__args[" + std::to_string(i) +
                           "] = (uint64_t)(uintptr_t) " + an + ";\n";
                }
                out += "\n\tIORPC rpc = {};\n";
                out += "\trpc.message = (IORPCMessageMach *)&request;\n";
                out += "\trpc.reply = (IORPCMessageMach *)&reply;\n";
                out += "\trpc.sendSize = sizeof(request);\n";
                out += "\trpc.replySize = sizeof(reply);\n";
                out += "\trpc.kernelContent = &request.content.__hdr;\n\n";
            }
            else {
                out += "\tIORPCMessage msg = {};\n";
                out += "\tmsg.msgid = " + c.name + "_" + m.name + "_ID;\n";
                out += "\tIORPC rpc = {};\n";
                out += "\trpc.kernelContent = &msg;\n\n";
            }
            out += "\tif (supermethod == nullptr) {\n";
            if (rpcRet == "void") {
                out += "\t\t" + call + "\n";
            }
            else if (m.ret == "void") {
                out += "\t\t" + call + "\n";
                out += "\t\treturn kIOReturnSuccess;\n";
            }
            else {
                out += "\t\treturn " + call + "\n";
            }
            out += "\t}\n";
            if (rpcRet == "void") {
                out += "\tsupermethod(this, rpc);\n";
            }
            else {
                out += "\tkern_return_t kr = supermethod(this, rpc);\n";
            }
            if (rpcRet != "void") {
                if (n == 0 || (takesRpc(m) && m.ret == "void")) {
                    out += "\treturn kr;\n";
                }
                else if (declTakesRpc(m)) {
                    out += "\tif (kr != kIOReturnSuccess) {\n";
                    out += "\t\treturn kr;\n";
                    out += "\t}\n";
                    out += "\treturn (kern_return_t)reply.content.__result;\n";
                }
                else {
                    out += "\tif (kr != kIOReturnSuccess) {\n";
                    out += "\t\treturn kr;\n";
                    out += "\t}\n";
                    out += "\treturn (" + rpcRet + ")reply.content.__result;\n";
                }
            }
            out += "}\n\n";
        }

        // A dext-side pure _Impl (IODispatchSource.iig Cancel) still has to
        // exist for the generated _Invoke and public wrapper: the default
        // returns unsupported and a dext subclass overrides it virtually.
        if (!c.owned) {
            for (const Method &m : c.methods) {
                if (!m.isPure || localOnly(m) || m.isStatic) {
                    continue;
                }
                out += m.ret + "\n";
                out += c.name + "::" + m.name + "_Impl(\n";
                out += "\t" + implArgs(m) + ")\n";
                out += "{\n";
                if (m.ret != "void") {
                    out += "\treturn " + defaultResult(m.ret) + ";\n";
                }
                out += "}\n\n";
            }
        }

        // A TYPE method on an owned class gets the CreateAction<M> factory
        // the header declares (OSAction.h:55-66): it allocates the action
        // bound to this object and the method's own message id, which is
        // what IOUserServer.cpp:6592 CreateActionKernelCompletion calls. The
        // sender uses the id of the TYPE method, and the kernel puts the
        // method's own in its place (IOUserServer.cpp:3185-3192 target).
        if (c.owned) {
            for (const Method &m : c.methods) {
                if (!hasActionFactory(unit, c, m)) {
                    continue;
                }
                out += "kern_return_t\n";
                out += c.name + "::CreateAction" + m.name + "(\n";
                out += "\tsize_t referenceSize, OSAction ** action)\n";
                out += "{\n";
                out += "\treturn OSAction::Create(this, " + c.name + "_" + m.name + "_ID, " +
                       typeID(c, m) + ", referenceSize, action);\n";
                out += "}\n\n";
            }
        }

        // LOCALONLY methods have no _Impl and no message: the kernel .cpp
        // implements them under their own name. Some kernel classes (dext-only
        // ones such as IOEventLink) leave theirs to a dext; a weak default
        // keeps the vtable complete without clashing with a kernel definition.
        for (const Method &m : c.methods) {
            if (!localOnly(m) || m.isStatic || familyClass(unit, c)) {
                continue;
            }
            if (c.owned && isCtorOrFree(m)) {
                // An owned class's header declares init/free itself; the
                // generated Methods macro leaves them out.
                continue;
            }
            std::string ret = declTakesRpc(m) ? "kern_return_t" : m.ret;
            out += "__attribute__((weak)) " + ret + "\n";
            out += c.name + "::" + m.name + "(\n";
            out += "\t" + declArgs(m) + ")" + constSuffix(m) + "\n";
            out += "{\n";
            if (ret != "void") {
                out += "\treturn " + defaultResult(ret) + ";\n";
            }
            out += "}\n\n";
        }
    }

    out += "#endif /* KERNEL */\n";
    return out;
}

bool writeFile(const std::string &path, const std::string &text, std::string &error)
{
    std::string tmp = path + ".iig-tmp";
    FILE *f = std::fopen(tmp.c_str(), "wb");
    if (!f) {
        error = "cannot write " + tmp;
        return false;
    }
    size_t written = std::fwrite(text.data(), 1, text.size(), f);
    // What the library still holds is written here, so a full disk can show only now.
    bool closed = std::fclose(f) == 0;
    if (written != text.size() || !closed) {
        error = "short write to " + tmp;
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        error = "cannot rename " + tmp + " to " + path;
        std::remove(tmp.c_str());
        return false;
    }
    return true;
}

} // namespace iig
