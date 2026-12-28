/*
 * PROJECT:     LiberNT host-native tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     A power component is active only while all the components it depends on are active
 * COPYRIGHT:   Copyright 2026 LinOS project
 */

#include "ntos/po/pofx.c"
#include <hostrt.h>

#define COMPONENTS 4
#define STEP (600 * 10000ULL)

static POHANDLE Handle;
static DEVICE_OBJECT Pdo;
static struct _DEVICE_NODE Node;
static ULONG Providers[COMPONENTS][COMPONENTS];
static ULONG ProviderCounts[COMPONENTS];
static ULONG Count;
static ULONG FState[COMPONENTS];
static BOOLEAN IsActive[COMPONENTS], Hold;
static LONG HeldComponent;
static PCSTR Case;

PDEVICE_NODE FASTCALL IopGetDeviceNode(PDEVICE_OBJECT DeviceObject) { (void)DeviceObject; return &Node; }
PDEVICE_OBJECT NTAPI IoGetDeviceAttachmentBaseRef(PDEVICE_OBJECT DeviceObject) { return DeviceObject; }

/* Every rule holds after every callback, not only at the end */
static VOID Check(VOID)
{
    ULONG i, j;

    for (i = 0; i < Count; i++)
    {
        for (j = 0; IsActive[i] && j < ProviderCounts[i]; j++)
        {
            HOST_CHECK_MSG(IsActive[Providers[i][j]] && FState[Providers[i][j]] == 0,
                           "%s: component %u is active without its provider %u", Case, i, Providers[i][j]);
        }
    }
}

static VOID NTAPI OnActive(PVOID Context, ULONG Component)
{
    (void)Context;
    IsActive[Component] = TRUE;
    Check();
}

static VOID NTAPI OnIdle(PVOID Context, ULONG Component)
{
    (void)Context;
    IsActive[Component] = FALSE;
    Check();
    PoFxCompleteIdleCondition(Handle, Component);
}

static VOID NTAPI OnIdleState(PVOID Context, ULONG Component, ULONG State)
{
    (void)Context;
    FState[Component] = State;
    Check();
    if (Hold && State == 0)
    {
        HeldComponent = (LONG)Component;
        return;
    }
    PoFxCompleteIdleState(Handle, Component);
}

static VOID NTAPI OnPower(PVOID Context) { (void)Context; PoFxReportDevicePoweredOn(Handle); }
static VOID NTAPI OnNoPower(PVOID Context) { (void)Context; PoFxCompleteDevicePowerNotRequired(Handle); }

static NTSTATUS Register(PCSTR Name)
{
    static PO_FX_COMPONENT_IDLE_STATE States[2];
    union { PO_FX_DEVICE_V3 Device; UCHAR Space[sizeof(PO_FX_DEVICE_V3) + COMPONENTS * sizeof(PO_FX_COMPONENT_V2)]; } u;
    ULONG i;

    Case = Name;
    Hold = FALSE;
    HeldComponent = -1;
    RtlZeroMemory(&u, sizeof(u));
    u.Device.Version = PO_FX_VERSION_V3;
    u.Device.ComponentCount = Count;
    u.Device.ComponentActiveConditionCallback = OnActive;
    u.Device.ComponentIdleConditionCallback = OnIdle;
    u.Device.ComponentIdleStateCallback = OnIdleState;
    u.Device.DevicePowerRequiredCallback = OnPower;
    u.Device.DevicePowerNotRequiredCallback = OnNoPower;
    for (i = 0; i < Count; i++)
    {
        IsActive[i] = TRUE;
        FState[i] = 0;
        u.Device.Components[i].IdleStateCount = 2;
        u.Device.Components[i].DeepestWakeableIdleState = 1;
        u.Device.Components[i].IdleStates = States;
        u.Device.Components[i].ProviderCount = ProviderCounts[i];
        u.Device.Components[i].Providers = ProviderCounts[i] ? Providers[i] : NULL;
    }
    return PoFxRegisterDevice(&Pdo, (PPO_FX_DEVICE)&u.Device, &Handle);
}

static VOID Depends(ULONG Component, ULONG Provider) { Providers[Component][ProviderCounts[Component]++] = Provider; }

static VOID Clear(ULONG Components)
{
    Count = Components;
    RtlZeroMemory(ProviderCounts, sizeof(ProviderCounts));
}

static VOID Pass(VOID)
{
    PROS_PO_FX_HANDLE FxHandle = ROS_PO_FX_HANDLE(Handle);

    HostSetInterruptTime(HostGetInterruptTime() + STEP);
    PopFxDispatchTransitions(FxHandle);
}

static VOID Start(VOID)
{
    ROS_PO_FX_HANDLE(Handle)->PnpStarted = TRUE;
    PoFxStartDevicePowerManagement(Handle);
}

static VOID Expect(PCSTR When, ULONG ActiveMask)
{
    ULONG i;

    for (i = 0; i < Count; i++)
    {
        BOOLEAN Wanted = (ActiveMask >> i) & 1;

        HOST_CHECK_MSG(IsActive[i] == Wanted && (FState[i] == 0) == Wanted, "%s: %s: component %u is %s in F%u", Case, When, i,
                       IsActive[i] ? "active" : "idle", FState[i]);
    }
}

/* The display adapter keeps its own components and leaves the shared one to its dependents */
static VOID SharedComponent(BOOLEAN Used)
{
    Clear(3);
    if (Used)
        Depends(0, 2);
    HOST_CHECK(Register(Used ? "a shared component in use" : "a shared component nobody uses") == STATUS_SUCCESS);
    PoFxActivateComponent(Handle, 0, 0);
    PoFxActivateComponent(Handle, 1, 0);
    Start();
    Pass();
    Expect("after the idle time", Used ? 7 : 3);
    PoFxIdleComponent(Handle, 0, 0);
    Pass();
    Expect("its user is idle", 2);
    PoFxActivateComponent(Handle, 0, 0);
    Expect("its user is back", Used ? 7 : 3);
    PoFxUnregisterDevice(Handle);
}

/* 0 needs 1 and 2, which both need 3; a provider is awaited however late it is ready */
static VOID Chain(VOID)
{
    Clear(4);
    Depends(0, 1);
    Depends(0, 2);
    Depends(1, 3);
    Depends(2, 3);
    HOST_CHECK(Register("a chain") == STATUS_SUCCESS);
    Start();
    Pass();
    Pass();
    Expect("nothing is used", 0);
    Hold = TRUE;
    PoFxActivateComponent(Handle, 0, 0);
    HOST_CHECK_MSG(HeldComponent == 3 && !IsActive[0] && !IsActive[1] && !IsActive[2], "%s: component %d is asked for first", Case, HeldComponent);
    Hold = FALSE;
    PoFxCompleteIdleState(Handle, 3);
    Expect("the last provider is ready", 15);
    PoFxActivateComponent(Handle, 2, 0);
    PoFxIdleComponent(Handle, 0, 0);
    Pass();
    Expect("one branch is used", 12);
    PoFxIdleComponent(Handle, 2, 0);
    Pass();
    Expect("nothing is used again", 0);
    PoFxUnregisterDevice(Handle);
    Expect("after the registration", 15);
}

static VOID Refused(VOID)
{
    Clear(2);
    Depends(0, 2);
    HOST_CHECK(Register("an unknown provider") == STATUS_INVALID_PARAMETER);
    Clear(2);
    Depends(0, 1);
    Depends(0, 1);
    HOST_CHECK(Register("a repeated provider") == STATUS_INVALID_PARAMETER);
    Clear(3);
    Depends(0, 1);
    Depends(1, 2);
    Depends(2, 0);
    HOST_CHECK(Register("a cycle") == STATUS_INVALID_PARAMETER);
}

int main(void)
{
    KeInitializeSpinLock(&PopFxHandleListLock);
    HostSetInterruptTime(STEP);
    SharedComponent(FALSE);
    SharedComponent(TRUE);
    Chain();
    Refused();
    HOST_CHECK_MSG(HostPoolAllocations == HostPoolFrees, "%u allocations, %u frees", HostPoolAllocations, HostPoolFrees);
    return HOST_CHECK_DONE();
}
