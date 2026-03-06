#include "MouseFilter.h"
create files with #include <ntddk.h>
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
}
FILTER_CONTEXT, * PFILTER_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(FILTER_CONTEXT, FilterGetContext);

#define RING_SIZE 256
static MOUSE_INPUT_DATA g_Ring[RING_SIZE];
static volatile LONG g_Head = 0;
static volatile LONG g_Tail = 0;
static WDFSPINLOCK g_RingLock;

static WDFDEVICE g_PdoDevice = NULL;

BOOLEAN RingPush(PMOUSE_INPUT_DATA pkt)
{
    BOOLEAN ok = FALSE;
    WdfSpinLockAcquire(g_RingLock);

    LONG next = (g_Head + 1) % RING_SIZE;
    if (next != g_Tail)
    {
        g_Ring[g_Head] = *pkt;
        g_Head = next;
        ok = TRUE;
    }

    WdfSpinLockRelease(g_RingLock);
    return ok;
}

BOOLEAN RingPop(PMOUSE_INPUT_DATA pkt)
{
    BOOLEAN ok = FALSE;
    WdfSpinLockAcquire(g_RingLock);

    if (g_Head != g_Tail)
    {
        *pkt = g_Ring[g_Tail];
        g_Tail = (g_Tail + 1) % RING_SIZE;
        ok = TRUE;
    }

    WdfSpinLockRelease(g_RingLock);
    return ok;
}

VOID MyServiceCallback(
    PDEVICE_OBJECT DevObj,
    PMOUSE_INPUT_DATA Start,
    PMOUSE_INPUT_DATA End
)
{
    WDFDEVICE wdf = WdfWdmDeviceGetWdfDeviceHandle(DevObj);
    PFILTER_CONTEXT ctx = FilterGetContext(wdf);

    PMOUSE_INPUT_DATA cur = Start;
    while (cur < End)
    {
        RingPush(cur);
        cur++;
    }

    ctx->OriginalCallback(DevObj, Start, End);
}

VOID EvtIoReadPdo(
    WDFQUEUE Queue,
    WDFREQUEST Request,
    size_t Length
)
{
    UNREFERENCED_PARAMETER(Queue);

    if (Length < sizeof(MOUSE_INPUT_DATA))
    {
        WdfRequestComplete(Request, STATUS_BUFFER_TOO_SMALL);
        return;
    }

    MOUSE_INPUT_DATA pkt;
    if (!RingPop(&pkt))
    {
        WdfRequestComplete(Request, STATUS_NO_MORE_ENTRIES);
        return;
    }

    PMOUSE_INPUT_DATA out;
    NTSTATUS status = WdfRequestRetrieveOutputBuffer(
        Request,
        sizeof(MOUSE_INPUT_DATA),
        (PVOID*)&out,
        NULL
    );

    if (!NT_SUCCESS(status))
    {
        WdfRequestComplete(Request, status);
        return;
    }

    *out = pkt;
    WdfRequestCompleteWithInformation(Request, STATUS_SUCCESS, sizeof(MOUSE_INPUT_DATA));
}

NTSTATUS CreateVirtualPdo(WDFDEVICE Parent)
{
    NTSTATUS status;
    PWDFDEVICE_INIT pInit = WdfPdoInitAllocate(Parent);
    if (!pInit) return STATUS_INSUFFICIENT_RESOURCES;

    UNICODE_STRING devId, instId, desc;
    RtlInitUnicodeString(&devId, L"ROOT\\VirtualMousePDO");
    WdfPdoInitAssignDeviceID(pInit, &devId);

    RtlInitUnicodeString(&instId, L"0000");
    WdfPdoInitAssignInstanceID(pInit, &instId);

    RtlInitUnicodeString(&desc, L"Virtual Mouse Output Device");
    WdfPdoInitAddDeviceText(pInit, &desc, &RTL_CONSTANT_STRING(L"en-US"), 0);
    WdfPdoInitSetDefaultLocale(pInit, &RTL_CONSTANT_STRING(L"en-US"));

    WDFDEVICE pdo;
    status = WdfDeviceCreate(&pInit, WDF_NO_OBJECT_ATTRIBUTES, &pdo);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG qCfg;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qCfg, WdfIoQueueDispatchSequential);
    qCfg.EvtIoRead = EvtIoReadPdo;

    WDFQUEUE queue;
    WdfIoQueueCreate(pdo, &qCfg, WDF_NO_OBJECT_ATTRIBUTES, &queue);

    UNICODE_STRING sym;
    RtlInitUnicodeString(&sym, L"\\DosDevices\\VirtualMousePDO");
    WdfDeviceCreateSymbolicLink(pdo, &sym);

    WdfFdoAddStaticChild(Parent, pdo);

    g_PdoDevice = pdo;
    return STATUS_SUCCESS;
}

VOID EvtIoInternalDeviceControl(
    WDFQUEUE Queue,
    WDFREQUEST Request,
    size_t OutLen,
    size_t InLen,
    ULONG Ioctl
)
{
    UNREFERENCED_PARAMETER(OutLen);
    UNREFERENCED_PARAMETER(InLen);

    WDFDEVICE dev = WdfIoQueueGetDevice(Queue);
    PFILTER_CONTEXT ctx = FilterGetContext(dev);

    if (Ioctl == IOCTL_INTERNAL_MOUSE_CONNECT)
    {
        PINTERNAL_MOUSE_CONNECT_DATA data;
        NTSTATUS status = WdfRequestRetrieveInputBuffer(
            Request,
            sizeof(INTERNAL_MOUSE_CONNECT_DATA),
            (PVOID*)&data,
            NULL
        );

        if (NT_SUCCESS(status))
        {
            ctx->OriginalCallback = (PMOUSE_CLASS_SERVICE_CALLBACK)data->ClassService;
            data->ClassService = MyServiceCallback;
        }
    }

    WdfRequestFormatRequestUsingCurrentType(Request);
    WdfRequestSend(Request, WdfDeviceGetIoTarget(dev), NULL);
}

NTSTATUS EvtDeviceAdd(
    WDFDRIVER Driver,
    PWDFDEVICE_INIT Init
)
{
    UNREFERENCED_PARAMETER(Driver);

    WdfFdoInitSetFilter(Init);

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, FILTER_CONTEXT);

    WDFDEVICE dev;
    NTSTATUS status = WdfDeviceCreate(&Init, &attrs, &dev);
    if (!NT_SUCCESS(status)) return status;

    WDF_IO_QUEUE_CONFIG qCfg;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&qCfg, WdfIoQueueDispatchParallel);
    qCfg.EvtIoInternalDeviceControl = EvtIoInternalDeviceControl;

    WDFQUEUE queue;
    WdfIoQueueCreate(dev, &qCfg, WDF_NO_OBJECT_ATTRIBUTES, &queue);

    return CreateVirtualPdo(dev);
}

NTSTATUS DriverEntry(
    PDRIVER_OBJECT DriverObject,
    PUNICODE_STRING RegistryPath
)
{
    WDF_DRIVER_CONFIG config;
    WDF_DRIVER_CONFIG_INIT(&config, EvtDeviceAdd);

    NTSTATUS status = WdfDriverCreate(
        DriverObject,
        RegistryPath,
        WDF_NO_OBJECT_ATTRIBUTES,
        &config,
        WDF_NO_HANDLE
    );

    if (!NT_SUCCESS(status)) return status;

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    return WdfSpinLockCreate(&attrs, &g_RingLock);
}