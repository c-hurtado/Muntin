#pragma once

#include <common/Telemetry/TraceBase.h>

struct Settings;

class Trace : public telemetry::TraceBase
{
public:
    class FancyZones : public telemetry::TraceBase
    {
    public:
        static void EnableFancyZones(bool enabled) noexcept;
        static void Error(const DWORD errorCode, std::wstring errorMessage, std::wstring methodName) noexcept;
    };

    static void SettingsTelemetry(const Settings& settings) noexcept;

};
