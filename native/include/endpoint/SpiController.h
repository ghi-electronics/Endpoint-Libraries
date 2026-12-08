// Chip-neutral entry point for SPI setup. Call once before using an SPI
// device: it brings up the bus and muxes its SCK/MISO/MOSI pins.
// Dispatches via BoardSupport::Current(). Chip select is not driven by
// the bus: use any GPIO pin.
//
//   using namespace GHIElectronics::Endpoint;
//   Core::SpiController::Initialize(Core::EPN256::Spi::Spi0);
//   auto device = Devices::Spi::SpiDevice::Create(Devices::Spi::SpiConnectionSettings(Core::EPN256::Spi::Spi0));
//   // ... transfer ...
//   Core::SpiController::UnInitialize(Core::EPN256::Spi::Spi0);
//
// Mirrors .NET's GHIElectronics.Endpoint.Core.SpiController.
#pragma once

#include "BoardSupport.h"

namespace GHIElectronics::Endpoint::Core {

struct SpiController {
    static void Initialize(int bus, int bufferSize = 2048) {
        BoardSupport::Current().SpiInitialize(bus, bufferSize);
    }

    static void UnInitialize(int bus) {
        BoardSupport::Current().SpiUnInitialize(bus);
    }
};

}  // namespace GHIElectronics::Endpoint::Core
