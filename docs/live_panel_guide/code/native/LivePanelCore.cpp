// LivePanelCore.cpp — minimal standalone example for the "live camera on a panel" guide.
// Target: Cyberpunk 2077 2.51 (EXE 3.0.5832351), RED4ext v1 plugin (SDK 1.1.0).
//
// What it does:
//   * hooks ent::Entity::Assemble (address hash 2182550867)
//   * finds a panel entity whose entRenderToTextureCameraComponent.virtualCameraName == kCameraName
//   * remembers the RTT / virtual camera / mesh / world-widget component pointers
//   * disables leftover cut-content trigger/collider components on that entity
//   * exposes LivePanel_Ping / LivePanel_Info / LivePanel_Activate / LivePanel_Reset natives
//
// kCameraName selects the strategy:
//   "virtual_camera_portal" -> Strategy 1: spawn the shipped base-game panel asset portal_4x8m.ent
//   "livepanel_cam_a_169"   -> Strategy 2: spawn your own cloned entity (must match your .ent)

#include <RED4ext/RED4ext.hpp>
#include <RED4ext/RTTITypes.hpp>
#include <RED4ext/ResourcePath.hpp>
#include <RED4ext/Scripting/Functions.hpp>
#include <RED4ext/Scripting/IScriptable.hpp>
#include <RED4ext/Scripting/Natives/entEntity.hpp>
#include <RED4ext/Scripting/Natives/entIComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/WorldWidgetComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/MeshComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/RenderToTextureCameraComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/VirtualCameraComponent.hpp>

#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

namespace
{
constexpr uint32_t kAssembleHash = 2182550867; // ent::Entity::Assemble (CP2077 2.51)
constexpr const char* kCameraName = "virtual_camera_portal";

std::mutex g_logMutex;
std::mutex g_mutex;
std::string g_logPath;
bool g_hooked = false;
void* g_assembleTarget = nullptr;

struct Panel
{
    bool captured = false;
    bool active = false;
    RED4ext::Handle<RED4ext::ent::Entity> entity;
    RED4ext::ent::RenderToTextureCameraComponent* rtt = nullptr;
    RED4ext::ent::VirtualCameraComponent* vcam = nullptr;
    RED4ext::WorldWidgetComponent* widget = nullptr;
    RED4ext::ent::MeshComponent* mesh = nullptr;
};
Panel g_panel;
uint64_t g_assembleCalls = 0;

void Log(const std::string& line)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logPath.empty())
        return;
    std::ofstream file(g_logPath, std::ios::app);
    if (file)
        file << line << "\n";
}

std::string Hex(const void* ptr)
{
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ptr)));
    return buffer;
}

bool IsExecutableMemory(const void* ptr)
{
    if (!ptr)
        return false;
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) != sizeof(mbi))
        return false;
    if (mbi.State != MEM_COMMIT)
        return false;
    const DWORD protect = mbi.Protect & 0xFF;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
           protect == PAGE_EXECUTE_WRITECOPY;
}

void* FindVtableSlot(void* object, size_t slot)
{
    if (!object)
        return nullptr;
    void** vt = *reinterpret_cast<void***>(object);
    if (!vt)
        return nullptr;
    void* target = vt[slot];
    return IsExecutableMemory(target) ? target : nullptr;
}

RED4ext::CClass* ClassOf(const char* name)
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    return rtti ? rtti->GetClass(name) : nullptr;
}

template <typename T>
bool ComponentIsA(RED4ext::ent::IComponent* component, const char* className)
{
    if (!component)
        return false;
    auto* cls = ClassOf(className);
    if (!cls)
        return false;
    auto* type = component->GetType();
    if (type && type->IsA(cls))
        return true;
    return component->nativeType && component->nativeType->IsA(cls);
}

using AssembleFn = bool (*)(RED4ext::ent::Entity*, uintptr_t);
AssembleFn g_assembleOriginal = nullptr;

void CapturePanel(RED4ext::ent::Entity* entity)
{
    if (!entity)
        return;

    RED4ext::ent::RenderToTextureCameraComponent* rtt = nullptr;
    RED4ext::ent::VirtualCameraComponent* vcam = nullptr;
    RED4ext::WorldWidgetComponent* widget = nullptr;
    RED4ext::ent::MeshComponent* mesh = nullptr;

    for (uint32_t i = 0; i < entity->components.Size(); ++i)
    {
        auto* comp = entity->components[i].GetPtr();
        if (!comp)
            continue;
        if (ComponentIsA<RED4ext::ent::RenderToTextureCameraComponent>(comp, "entRenderToTextureCameraComponent"))
            rtt = reinterpret_cast<RED4ext::ent::RenderToTextureCameraComponent*>(comp);
        else if (ComponentIsA<RED4ext::ent::VirtualCameraComponent>(comp, "entVirtualCameraComponent"))
            vcam = reinterpret_cast<RED4ext::ent::VirtualCameraComponent*>(comp);
        else if (ComponentIsA<RED4ext::WorldWidgetComponent>(comp, "WorldWidgetComponent"))
            widget = reinterpret_cast<RED4ext::WorldWidgetComponent*>(comp);
        else if (ComponentIsA<RED4ext::ent::MeshComponent>(comp, "entMeshComponent") && !mesh)
            mesh = reinterpret_cast<RED4ext::ent::MeshComponent*>(comp);
    }

    if (!rtt)
        return;
    const char* name = rtt->virtualCameraName.ToString();
    if (!name || std::strcmp(name, kCameraName) != 0)
        return;
    if (!vcam || !widget || !mesh)
    {
        Log(std::string("CAPTURE_PARTIAL camera=") + name + " vcam=" + (vcam ? "1" : "0") + " widget=" +
            (widget ? "1" : "0") + " mesh=" + (mesh ? "1" : "0"));
        return;
    }

    // Disable leftover cut-content trigger areas / collider on this entity.
    uint32_t disabled = 0;
    for (uint32_t i = 0; i < entity->components.Size(); ++i)
    {
        auto* comp = entity->components[i].GetPtr();
        if (!comp || comp == reinterpret_cast<RED4ext::ent::IComponent*>(entity->transformComponent))
            continue;
        const bool keep = comp == reinterpret_cast<RED4ext::ent::IComponent*>(rtt) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(vcam) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(widget) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(mesh);
        if (!keep && comp->isEnabled)
        {
            comp->isEnabled = false;
            ++disabled;
        }
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    g_panel = Panel{};
    g_panel.captured = true;
    g_panel.entity = RED4ext::Handle<RED4ext::ent::Entity>(entity);
    g_panel.rtt = rtt;
    g_panel.vcam = vcam;
    g_panel.widget = widget;
    g_panel.mesh = mesh;

    std::ostringstream out;
    out << "CAPTURE camera=" << name << " entity=" << Hex(entity) << " rtt=" << Hex(rtt) << " vcam=" << Hex(vcam)
        << " mesh=" << Hex(mesh) << " widget=" << Hex(widget) << " rttRes=" << rtt->resolutionWidth << "x"
        << rtt->resolutionHeight << " vcamRes=" << vcam->resolutionWidth << "x" << vcam->resolutionHeight
        << " fov=" << rtt->fov << "/" << vcam->fov << " rttOn=" << (rtt->isEnabled ? 1 : 0)
        << " vcamOn=" << (vcam->isEnabled ? 1 : 0) << " disabledExtras=" << disabled;
    Log(out.str());
}

bool OnAssemble(RED4ext::ent::Entity* entity, uintptr_t context)
{
    const bool result = g_assembleOriginal ? g_assembleOriginal(entity, context) : false;
    ++g_assembleCalls;
    if (entity)
        CapturePanel(entity);
    return result;
}

void CallVirtualCameraEnable(RED4ext::ent::VirtualCameraComponent* vcam, bool enabled)
{
    if (!vcam)
        return;
    const bool wasEnabled = vcam->isEnabled;
    if (enabled)
    {
        vcam->isEnabled = true;
        if (!wasEnabled)
        {
            if (auto* slot48 = FindVtableSlot(vcam, 48))
                reinterpret_cast<void (*)(void*)>(slot48)(vcam);
        }
    }
    else
    {
        vcam->isEnabled = false;
        if (wasEnabled)
        {
            if (auto* slot50 = FindVtableSlot(vcam, 50))
                reinterpret_cast<void (*)(void*)>(slot50)(vcam);
        }
    }
}

void CallRttToggle(RED4ext::ent::RenderToTextureCameraComponent* rtt, bool enabled)
{
    if (!rtt)
        return;
    rtt->isEnabled = enabled;
    if (auto* slot60 = FindVtableSlot(rtt, 60))
        reinterpret_cast<void (*)(void*, int)>(slot60)(rtt, enabled ? 1 : 0);
}

std::string Activate(bool enabled)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& p = g_panel;
    if (!p.captured || !p.rtt || !p.vcam)
        return "NO_PANEL";
    if (enabled)
    {
        CallVirtualCameraEnable(p.vcam, true);
        CallRttToggle(p.rtt, true);
        if (p.mesh)
            p.mesh->isEnabled = true;
        if (p.widget)
            p.widget->isEnabled = true;
        p.active = true;
    }
    else
    {
        CallRttToggle(p.rtt, false);
        CallVirtualCameraEnable(p.vcam, false);
        if (p.mesh)
            p.mesh->isEnabled = false;
        if (p.widget)
            p.widget->isEnabled = false;
        p.active = false;
    }
    std::ostringstream out;
    out << "ACTIVATE captured=1 enabled=" << (enabled ? 1 : 0) << " rttOn=" << (p.rtt->isEnabled ? 1 : 0)
        << " vcamOn=" << (p.vcam->isEnabled ? 1 : 0) << " meshOn=" << (p.mesh && p.mesh->isEnabled ? 1 : 0)
        << " widgetOn=" << (p.widget && p.widget->isEnabled ? 1 : 0);
    return out.str();
}

std::string Info()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& p = g_panel;
    std::ostringstream out;
    out << "captured=" << (p.captured ? 1 : 0) << " active=" << (p.active ? 1 : 0)
        << " assembleCalls=" << g_assembleCalls;
    if (p.captured && p.rtt)
    {
        const char* name = p.rtt->virtualCameraName.ToString();
        out << " entity=" << Hex(p.entity.GetPtr()) << " rtt=" << Hex(p.rtt) << " vcam=" << Hex(p.vcam)
            << " mesh=" << Hex(p.mesh) << " widget=" << Hex(p.widget)
            << " rttOn=" << (p.rtt->isEnabled ? 1 : 0) << " vcamOn=" << (p.vcam && p.vcam->isEnabled ? 1 : 0)
            << " camName=" << (name ? name : "?");
    }
    return out.str();
}

void LivePanel_Ping(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                    const RED4ext::rtti::IType*)
{
    if (aOut)
    {
        RED4ext::CString result("LivePanelCore OK");
        *aOut = result;
    }
}

void LivePanel_Info(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                    const RED4ext::rtti::IType*)
{
    const std::string text = Info();
    Log("INFO " + text);
    if (aOut)
    {
        RED4ext::CString result(text.c_str());
        *aOut = result;
    }
}

void LivePanel_Activate(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                        const RED4ext::rtti::IType*)
{
    int32_t enabled = 1;
    RED4ext::GetParameter(aFrame, &enabled);
    aFrame->code++;
    const std::string text = Activate(enabled != 0);
    Log(text);
    if (aOut)
    {
        RED4ext::CString result(text.c_str());
        *aOut = result;
    }
}

void LivePanel_Reset(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                     const RED4ext::rtti::IType*)
{
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_panel = Panel{};
    }
    Log("RUNTIME_RESET");
    if (aOut)
    {
        RED4ext::CString result("RESET");
        *aOut = result;
    }
}

template <typename Fn>
void RegisterNative(RED4ext::CRTTISystem* rtti, const char* name, Fn fn, std::initializer_list<const char*> paramTypes)
{
    const RED4ext::CBaseFunction::Flags flags = {.isNative = true, .isStatic = true};
    auto* function = RED4ext::CGlobalFunction::Create(name, name, fn);
    function->flags = flags;
    function->SetReturnType("String");
    int32_t index = 0;
    for (const char* paramType : paramTypes)
    {
        const std::string paramName = "arg" + std::to_string(index++);
        function->AddParam(paramType, paramName.c_str());
    }
    rtti->RegisterFunction(function);
}

void RegisterTypes()
{
}

void PostRegisterTypes()
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    if (!rtti)
        return;
    RegisterNative(rtti, "LivePanel_Ping", &LivePanel_Ping, {});
    RegisterNative(rtti, "LivePanel_Info", &LivePanel_Info, {});
    RegisterNative(rtti, "LivePanel_Activate", &LivePanel_Activate, {"Int32"});
    RegisterNative(rtti, "LivePanel_Reset", &LivePanel_Reset, {});
    Log("NATIVES_REGISTERED");
}
} // namespace

RED4EXT_C_EXPORT bool RED4EXT_CALL Main(RED4ext::v1::PluginHandle aHandle, RED4ext::v1::EMainReason aReason,
                                        const RED4ext::v1::Sdk* aSdk)
{
    switch (aReason)
    {
    case RED4ext::v1::EMainReason::Load:
    {
        wchar_t modulePath[MAX_PATH]{};
        HMODULE module = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&Main), &module) &&
            GetModuleFileNameW(module, modulePath, MAX_PATH) > 0)
        {
            std::wstring path = modulePath;
            const size_t slash = path.find_last_of(L"\\/");
            if (slash != std::wstring::npos)
            {
                path = path.substr(0, slash + 1) + L"LivePanelCore.log";
                char narrow[MAX_PATH * 2]{};
                WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, narrow, sizeof(narrow), nullptr, nullptr);
                g_logPath = narrow;
            }
        }
        Log("LOAD LivePanelCore");

        auto* rtti = RED4ext::CRTTISystem::Get();
        if (rtti)
        {
            rtti->AddRegisterCallback(RegisterTypes);
            rtti->AddPostRegisterCallback(PostRegisterTypes);
        }

        if (aSdk && aSdk->hooking)
        {
            auto assemble = RED4ext::UniversalRelocBase::Resolve(kAssembleHash);
            if (assemble &&
                aSdk->hooking->Attach(aHandle, reinterpret_cast<void*>(assemble), reinterpret_cast<void*>(&OnAssemble),
                                      reinterpret_cast<void**>(&g_assembleOriginal)))
            {
                g_assembleTarget = reinterpret_cast<void*>(assemble);
                g_hooked = true;
                Log(std::string("HOOK_OK assemble=") + Hex(g_assembleTarget));
            }
            else
            {
                Log("HOOK_FAIL");
            }
        }
        break;
    }
    case RED4ext::v1::EMainReason::Unload:
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_panel.captured && g_panel.rtt)
            {
                CallRttToggle(g_panel.rtt, false);
                CallVirtualCameraEnable(g_panel.vcam, false);
            }
            g_panel = Panel{};
        }
        if (g_hooked && aSdk && aSdk->hooking && g_assembleTarget)
            aSdk->hooking->Detach(aHandle, g_assembleTarget);
        g_hooked = false;
        g_assembleTarget = nullptr;
        Log("UNLOAD");
        break;
    }
    }
    return true;
}

RED4EXT_C_EXPORT void RED4EXT_CALL Query(RED4ext::v1::PluginInfo* aInfo)
{
    aInfo->name = L"LivePanelCore";
    aInfo->author = L"LivePanel";
    aInfo->version = RED4EXT_V1_SEMVER(0, 1, 0);
    aInfo->runtime = RED4EXT_V1_RUNTIME_VERSION_LATEST;
    aInfo->sdk = RED4EXT_V1_SDK_VERSION_CURRENT;
}

RED4EXT_C_EXPORT uint32_t RED4EXT_CALL Supports()
{
    return RED4EXT_API_VERSION_1;
}
