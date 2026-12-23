#pragma once
#include <circle/usb/usbdevice.h>
#include <circle/usb/usbendpoint.h>
#include <circle/usb/usbhostcontroller.h>
class CUSBFunction {
 public:
  CUSBFunction(CUSBFunction* p) : parent(p) {}
  CUSBFunction(CUSBDevice* d, CUSBHostController* h) : dev(d), host(h) {}
  virtual ~CUSBFunction() {}
  virtual boolean Configure() { return FALSE; }
  CUSBDevice* GetDevice() { return parent ? parent->GetDevice() : dev; }
  CUSBHostController* GetHost() { return parent ? parent->GetHost() : host; }
  CUSBEndpoint* GetEndpoint0() { return parent ? parent->GetEndpoint0() : &ep0; }
  CUSBEndpoint ep0{nullptr};   // no descriptor: the host's ep0 queue
  CUSBFunction* parent = nullptr;
  CUSBDevice* dev = nullptr;
  CUSBHostController* host = nullptr;
};
