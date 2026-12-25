// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026 The GRAPHYX Authors
//
// Image4.kext: started with the platform expert in the boot kernel
// collection, before xnu initialises its trust cache runtime
// (osfmk/kern/startup.c). Its start registers the Image4 and AMFI interfaces
// xnu requires to be in place before late-const is applied, and the MAC
// policy that checks code signatures against the trust caches (ADR-165).

#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <mach/kmod.h>

extern "C" int image4_register(void);

static bool image4_registered = false;

static void Image4Register(void)
{
    if (image4_registered)
        return;
    // A policy that did not register would leave signed code unchecked
    // against the trust caches; stop rather than boot that way.
    if (image4_register() != 0)
        panic("Image4: the trust cache code signature policy did not register");
    image4_registered = true;
    IOLog("Image4: Image4 and AMFI trust cache interfaces registered\n");
}

class Image4 : public IOService {
    OSDeclareDefaultStructors(Image4);

  public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
};

#define super IOService
OSDefineMetaClassAndStructors(Image4, IOService);

bool Image4::start(IOService *provider)
{
    if (!super::start(provider))
        return false;
    Image4Register();
    return true;
}

void Image4::stop(IOService *provider)
{
    super::stop(provider);
}

extern "C" kern_return_t Image4_start(struct kmod_info *, void *);
extern "C" kern_return_t Image4_stop(struct kmod_info *, void *);

extern "C" kern_return_t Image4_start(struct kmod_info *, void *)
{
    Image4Register();
    return KERN_SUCCESS;
}

extern "C" kern_return_t Image4_stop(struct kmod_info *, void *)
{
    return KERN_SUCCESS;
}
