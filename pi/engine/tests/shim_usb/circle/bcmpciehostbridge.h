#pragma once
#define PCIE_BUS_XHCI 0
struct CBcmPCIeHostBridge { static unsigned long GetDMAAddress (unsigned) { return 0; } };   // the Pi 4's VL805 (XHCI_TO_DMA)
