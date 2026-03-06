#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntddmou.h>

typedef VOID(*PMOUSE_CLASS_SERVICE_CALLBACK)(
    PDEVICE_OBJECT,
    PMOUSE_INPUT_DATA,
    PMOUSE_INPUT_DATA
    );

typedef struct _FILTER_CONTEXT
{
    PMOUSE_CLASS_SERVICE_CALLBACK OriginalCallback;
} FILTER_CONTEXT, * PFILTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FILTER_CONTEXT, FilterGetContext);

#define RING_SIZE 256

extern MOUSE_INPUT_DATA g_Ring[RING_SIZE];
extern volatile LONG g_Head;
extern volatile LONG g_Tail;
extern WDFSPINLOCK g_RingLock;

BOOLEAN RingPush(PMOUSE_INPUT_DATA pkt);
BOOLEAN RingPop(PMOUSE_INPUT_DATA pkt);

EVT_WDF_DRIVER_DEVICE_ADD EvtDeviceAdd;
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL EvtIoInternalDeviceControl;
EVT_WDF_IO_QUEUE_IO_READ EvtIoReadPdo;

NTSTATUS CreateVirtualPdo(WDFDEVICE Parent);
#pragma once
