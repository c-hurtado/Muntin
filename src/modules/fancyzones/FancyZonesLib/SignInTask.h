#pragma once

// Start at sign-in: a scheduled task of the current user that starts this Muntin.exe shortly after sign-in. A shortcut in the
// Startup folder, which older versions made, is skipped when Explorer restarts while it is still working through startup apps.
namespace SignInTask
{
    bool Enabled() noexcept;

    // Turning it on or off also removes the old Startup shortcut. False: nothing changed (logged)
    bool Set(bool start) noexcept;

    // An old Startup shortcut (also the one the installer writes) becomes the task. The shortcut stays when the task can't be made.
    void Migrate() noexcept;
}
