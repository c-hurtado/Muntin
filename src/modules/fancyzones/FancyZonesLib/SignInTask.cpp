#include "pch.h"
#include "SignInTask.h"

#include <KnownFolders.h>
#include <ShlObj.h>
#include <wil/com.h>
#include <taskschd.h>
#define SECURITY_WIN32
#include <security.h>

#include <common/logger/logger.h>

#pragma comment(lib, "taskschd.lib")
#pragma comment(lib, "secur32.lib")

namespace
{
    std::wstring UserAccount()
    {
        wchar_t name[512]{};
        ULONG size = ARRAYSIZE(name);
        return GetUserNameExW(NameSamCompatible, name, &size) ? std::wstring{ name, size } : std::wstring{};
    }

    // One per user: task names are shared by everyone on the PC. installer\Muntin.iss removes it through "Muntin.exe startup off".
    std::wstring TaskName()
    {
        const auto account = UserAccount();
        return L"Muntin at sign-in (" + account.substr(account.find_last_of(L'\\') + 1) + L")";
    }

    std::wstring ShortcutPath()
    {
        wil::unique_cotaskmem_string folder;
        return SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &folder)) ? std::wstring{ folder.get() } + L"\\Muntin.lnk" : std::wstring{};
    }

    bool ShortcutExists()
    {
        const auto path = ShortcutPath();
        return !path.empty() && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
    }

    std::wstring Escaped(const std::wstring& text)
    {
        std::wstring result;
        for (const wchar_t c : text)
        {
            switch (c)
            {
            case L'&': result += L"&amp;"; break;
            case L'<': result += L"&lt;"; break;
            case L'>': result += L"&gt;"; break;
            default: result += c;
            }
        }

        return result;
    }

    // The defaults of a new task would not start it on battery, end it after three days and run it below normal priority
    std::wstring Definition()
    {
        wchar_t exe[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
        const auto user = Escaped(UserAccount());
        return L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
               L"<Triggers><LogonTrigger><UserId>" + user + L"</UserId><Delay>PT30S</Delay></LogonTrigger></Triggers>"
               L"<Principals><Principal id=\"Author\"><UserId>" + user + L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>LeastPrivilege</RunLevel></Principal></Principals>"
               L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
               L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>"
               L"<Actions Context=\"Author\"><Exec><Command>" + Escaped(exe) + L"</Command></Exec></Actions></Task>";
    }

    wil::com_ptr<ITaskFolder> RootFolder()
    {
        const auto service = wil::CoCreateInstance<ITaskService>(CLSID_TaskScheduler, CLSCTX_INPROC_SERVER);
        const VARIANT none{};
        THROW_IF_FAILED(service->Connect(none, none, none, none));
        wil::com_ptr<ITaskFolder> folder;
        THROW_IF_FAILED(service->GetFolder(wil::make_bstr(L"\\").get(), &folder));
        return folder;
    }

    bool TaskExists()
    {
        wil::com_ptr<IRegisteredTask> task;
        return SUCCEEDED(RootFolder()->GetTask(wil::make_bstr(TaskName().c_str()).get(), &task));
    }

    void Register()
    {
        const VARIANT none{};
        wil::com_ptr<IRegisteredTask> task;
        THROW_IF_FAILED(RootFolder()->RegisterTask(wil::make_bstr(TaskName().c_str()).get(), wil::make_bstr(Definition().c_str()).get(), TASK_CREATE_OR_UPDATE, none, none, TASK_LOGON_INTERACTIVE_TOKEN, none, &task));
    }

    void Unregister()
    {
        const HRESULT result = RootFolder()->DeleteTask(wil::make_bstr(TaskName().c_str()).get(), 0);
        if (result != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
        {
            THROW_IF_FAILED(result);
        }
    }

    void RemoveShortcut()
    {
        const auto path = ShortcutPath();
        if (!path.empty() && !DeleteFileW(path.c_str()))
        {
            THROW_LAST_ERROR_IF(GetLastError() != ERROR_FILE_NOT_FOUND);
        }
    }
}

bool SignInTask::Enabled() noexcept
{
    try
    {
        // A shortcut that couldn't become the task still starts Muntin
        return ShortcutExists() || TaskExists();
    }
    catch (...)
    {
        Logger::error(L"Start at sign-in couldn't be read: {:#x}", static_cast<uint32_t>(wil::ResultFromCaughtException()));
        return false;
    }
}

bool SignInTask::Set(bool start) noexcept
{
    try
    {
        if (start)
        {
            Register();
        }
        else
        {
            Unregister();
        }

        RemoveShortcut();
        return true;
    }
    catch (...)
    {
        Logger::error(L"Start at sign-in couldn't be changed: {:#x}", static_cast<uint32_t>(wil::ResultFromCaughtException()));
        return false;
    }
}

void SignInTask::Migrate() noexcept
{
    if (ShortcutExists())
    {
        Set(true);
    }
}
