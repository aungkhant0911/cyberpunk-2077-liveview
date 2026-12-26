#include <RED4ext/RED4ext.hpp>
#include <RED4ext/RTTITypes.hpp>
#include <RED4ext/ResourcePath.hpp>
#include <RED4ext/Scripting/Functions.hpp>
#include <RED4ext/Scripting/IScriptable.hpp>
#include <RED4ext/Scripting/Utils.hpp>
#include <RED4ext/Scripting/Natives/entEntity.hpp>
#include <RED4ext/Scripting/Natives/entIComponent.hpp>
#include <RED4ext/Scripting/Natives/entIPlacedComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/Quaternion.hpp>
#include <RED4ext/Scripting/Natives/Generated/Vector2.hpp>
#include <RED4ext/Scripting/Natives/Generated/Vector3.hpp>
#include <RED4ext/Scripting/Natives/Generated/Vector4.hpp>
#include <RED4ext/Scripting/Natives/Generated/WorldTransform.hpp>
#include <RED4ext/Scripting/Natives/Generated/WorldWidgetComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/world/ui/MeshTargetBinding.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/MeshComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/RenderToTextureCameraComponent.hpp>
#include <RED4ext/Scripting/Natives/Generated/ent/VirtualCameraComponent.hpp>

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>
#include <string>

namespace
{
constexpr const char* kPluginVersion = "0.3.1";
constexpr uint32_t kAssembleHash = 2182550867;     // ent::Entity::Assemble (CP2077 2.51)
constexpr uint32_t kSetTransformHash = 1828854026; // ent::IPlacedComponent::SetTransform

std::mutex g_logMutex;
std::filesystem::path g_logPath;
RED4ext::v1::PluginHandle g_handle = nullptr;
const RED4ext::v1::Sdk* g_sdk = nullptr;

std::filesystem::path GetPluginDirectory()
{
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&GetPluginDirectory), &module))
    {
        return {};
    }

    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH)
    {
        return {};
    }
    return std::filesystem::path(path).parent_path();
}

std::string Timestamp()
{
    SYSTEMTIME time{};
    GetLocalTime(&time);
    char buffer[40]{};
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay,
                  time.wHour, time.wMinute, time.wSecond);
    return buffer;
}

void LogToFile(const char* channel, const std::string& message)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logPath.empty())
    {
        return;
    }
    std::ofstream file(g_logPath, std::ios::app);
    if (file)
    {
        file << "[" << Timestamp() << "] [" << channel << "] " << message << "\n";
    }
}

void LogInfo(const char* channel, const std::string& message)
{
    LogToFile(channel, message);
    if (g_sdk && g_sdk->logger && g_sdk->logger->Info)
    {
        g_sdk->logger->Info(g_handle, message.c_str());
    }
}

template <typename T>
std::string HexPtr(T* ptr)
{
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(ptr)));
    return buffer;
}

std::string HexU64(uint64_t value)
{
    char buffer[32]{};
    std::snprintf(buffer, sizeof(buffer), "0x%llx", static_cast<unsigned long long>(value));
    return buffer;
}

bool IsExecutableMemory(const void* ptr)
{
    if (!ptr)
    {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) != sizeof(mbi))
    {
        return false;
    }
    if (mbi.State != MEM_COMMIT)
    {
        return false;
    }
    const DWORD protect = mbi.Protect & 0xFF;
    return protect == PAGE_EXECUTE || protect == PAGE_EXECUTE_READ || protect == PAGE_EXECUTE_READWRITE ||
           protect == PAGE_EXECUTE_WRITECOPY;
}

RED4ext::CClass* ClassOf(const char* name)
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    return rtti ? rtti->GetClass(name) : nullptr;
}

void* FindVtableSlot(void* object, size_t slot)
{
    if (!object)
    {
        return nullptr;
    }
    void** vt = *reinterpret_cast<void***>(object);
    if (!vt)
    {
        return nullptr;
    }
    void* target = vt[slot];
    return IsExecutableMemory(target) ? target : nullptr;
}

template <typename T>
bool ComponentIsA(RED4ext::ent::IComponent* component, const char* className)
{
    if (!component)
    {
        return false;
    }
    auto* cls = ClassOf(className);
    if (!cls)
    {
        return false;
    }
    auto* type = component->GetType();
    if (type && type->IsA(cls))
    {
        return true;
    }
    return component->nativeType && component->nativeType->IsA(cls);
}

using AssembleFn = bool (*)(RED4ext::ent::Entity*, uintptr_t);
AssembleFn g_assembleOriginal = nullptr;
void* g_assembleTarget = nullptr;

using SetTransformFn = void (*)(RED4ext::ent::IPlacedComponent*, const RED4ext::WorldTransform&);
SetTransformFn g_setTransform = nullptr;

struct Panel
{
    bool valid = false;
    bool active = false;
    bool displayEnabled = true;
    bool meshMovedAway = false;
    bool hasDesiredScale = false;
    RED4ext::Vector3 desiredScale{1.0f, 1.0f, 1.0f};
    int slot = -1;
    std::string slotKey;
    std::string aspectKey;
    RED4ext::ent::Entity* entity = nullptr;
    RED4ext::ent::RenderToTextureCameraComponent* rtt = nullptr;
    RED4ext::ent::VirtualCameraComponent* vcam = nullptr;
    RED4ext::WorldWidgetComponent* widget = nullptr;
    RED4ext::ent::MeshComponent* mesh = nullptr;
    // Attachment: follow an anchor entity (player / NPC) every frame.
    bool attached = false;
    RED4ext::ent::Entity* anchor = nullptr;
    float attachDist = 0.0f;
    float attachHeight = 0.0f;
};

std::mutex g_mutex;
Panel g_panels[4];

// Spawn-time property overrides queued by the public API before the entity is captured.
// Applied in CapturePanel (before auto-activation) and then cleared.
struct PendingProps
{
    bool hasSize = false;
    float width = 0.0f;
    float height = 0.0f;
    bool hasFov = false;
    float fov = 0.0f;
};
PendingProps g_pending[4];

// Screen-only entities (mesh + WorldWidget, no active camera/RTT): tracked for pose control.
struct Screen
{
    bool valid = false;
    RED4ext::ent::Entity* entity = nullptr;
    RED4ext::ent::MeshComponent* mesh = nullptr;
    RED4ext::WorldWidgetComponent* widget = nullptr;
    // Attachment: follow an anchor entity (player / NPC) every frame.
    bool attached = false;
    RED4ext::ent::Entity* anchor = nullptr;
    float attachDist = 0.0f;
    float attachHeight = 0.0f;
};
constexpr int kMaxScreens = 8;
Screen g_screens[kMaxScreens];
std::recursive_mutex g_attachMutex;
uint64_t g_captureCount = 0;
uint64_t g_activateCount = 0;
uint64_t g_poseCount = 0;
bool g_hooked = false;

std::atomic<void*> g_rttSlots[4]{};
std::atomic<void*> g_vcamSlots[4]{};
std::atomic<uint64_t> g_tickOurs[4]{};
std::atomic<uint64_t> g_submitOurs[4]{};
std::atomic<uint64_t> g_camOurs[4]{};
std::atomic<bool> g_firstTickLogged[4]{};
std::atomic<bool> g_firstSubmitLogged[4]{};
std::atomic<bool> g_firstCamLogged[4]{};
std::atomic<uint64_t> g_rttTickCalls{0};
std::atomic<uint64_t> g_rttSubmitCalls{0};
std::atomic<uint64_t> g_camSubmitCalls{0};

const char* SlotName(int slot)
{
    static constexpr const char* kNames[4] = {"a", "b", "c", "d"};
    return slot >= 0 && slot < 4 ? kNames[slot] : "?";
}

bool IsKnownAspect(const std::string& key)
{
    return key == "169" || key == "21" || key == "11" || key == "43" || key == "diag1" || key == "diag2";
}

bool ParseCameraName(const char* cameraName, int& slotOut, std::string& aspectOut)
{
    if (!cameraName)
    {
        return false;
    }
    static constexpr const char* kPrefix = "liveview_cam_";
    const size_t prefixLen = std::strlen(kPrefix);
    if (std::strncmp(cameraName, kPrefix, prefixLen) != 0)
    {
        return false;
    }
    const std::string text(cameraName);
    if (text.size() <= prefixLen + 2)
    {
        return false;
    }
    const char slotChar = static_cast<char>(std::tolower(static_cast<unsigned char>(text[prefixLen])));
    if (slotChar < 'a' || slotChar > 'd' || text[prefixLen + 1] != '_')
    {
        return false;
    }
    const std::string aspect = text.substr(prefixLen + 2);
    if (!IsKnownAspect(aspect))
    {
        return false;
    }
    slotOut = slotChar - 'a';
    aspectOut = aspect;
    return true;
}

bool ApplyEntityTransform(RED4ext::ent::Entity* entity, float x, float y, float z, float qi, float qj, float qk,
                          float qr)
{
    if (!entity || !entity->transformComponent)
    {
        return false;
    }

    RED4ext::WorldTransform transform{};
    transform.Position = RED4ext::WorldPosition(RED4ext::Vector4{x, y, z, 1.0f});
    transform.Orientation = RED4ext::Quaternion{qi, qj, qk, qr};

    if (g_setTransform)
    {
        g_setTransform(entity->transformComponent, transform);
        return true;
    }

    entity->transformComponent->worldTransform = transform;
    entity->transformComponent->localTransform = transform;
    return true;
}

bool ApplyRootTransform(Panel& panel, float x, float y, float z, float qi, float qj, float qk, float qr)
{
    return ApplyEntityTransform(panel.entity, x, y, z, qi, qj, qk, qr);
}

// Queries the engine's own "forward" direction for an entity (Entity::GetWorldForward), trying the
// class names it can be registered under. Returns false when the script function is unavailable.
bool TryGetWorldForward(RED4ext::ent::Entity* anchor, float& fx, float& fy)
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    if (!rtti)
    {
        return false;
    }
    static const char* kClasses[] = {"entEntity", "Entity", "gameObject", "GameObject"};
    for (const char* className : kClasses)
    {
        auto* cls = rtti->GetClass(className);
        if (!cls)
        {
            continue;
        }
        auto* fn = cls->GetFunction("GetWorldForward");
        if (!fn)
        {
            continue;
        }
        RED4ext::Vector4 fwd{};
        if (RED4ext::ExecuteFunction(static_cast<void*>(anchor), fn, &fwd))
        {
            fx = fwd.X;
            fy = fwd.Y;
            return true;
        }
    }
    return false;
}

// Computes the world pose for an entity attached to `anchor`:
//   root position = anchor position + horizontal forward * dist, z + (1.58 - 1.6) + heightDelta
//   root orientation = anchor orientation rotated 180 degrees around Z: (-qj, qi, qr, -qk)
// (identical to the verified LiveViewDev Follow math).
bool ComputeAttachPose(RED4ext::ent::Entity* anchor, float dist, float heightDelta, float& ox, float& oy,
                       float& oz, float& oqi, float& oqj, float& oqk, float& oqr)
{
    if (!anchor || !anchor->transformComponent)
    {
        return false;
    }
    const auto& wt = anchor->transformComponent->worldTransform;
    const auto pos = wt.Position.AsVector3();
    const auto& q = wt.Orientation;

    float fx = 0.0f;
    float fy = 0.0f;
    if (!TryGetWorldForward(anchor, fx, fy))
    {
        // Fallback: rotate local +X by the quaternion (quaternion fields i=x, j=y, k=z, r=w).
        const float i = q.i, j = q.j, k = q.k, r = q.r;
        fx = 1.0f - 2.0f * (j * j + k * k);
        fy = 2.0f * (i * j + k * r);
    }
    float fl = std::sqrt(fx * fx + fy * fy);
    if (fl < 0.0001f)
    {
        fx = 1.0f;
        fy = 0.0f;
        fl = 1.0f;
    }
    fx /= fl;
    fy /= fl;

    ox = pos.X + fx * dist;
    oy = pos.Y + fy * dist;
    oz = pos.Z + (1.58f - 1.6f) + heightDelta;
    oqi = -q.j;
    oqj = q.i;
    oqk = q.r;
    oqr = -q.k;
    return true;
}

// Per-frame update for attached panels and screens, driven from the RTT tick hook.
void UpdateAttachments()
{
    std::lock_guard<std::recursive_mutex> lock(g_attachMutex);
    float x = 0.0f, y = 0.0f, z = 0.0f, qi = 0.0f, qj = 0.0f, qk = 0.0f, qr = 1.0f;
    for (int i = 0; i < 4; ++i)
    {
        auto& panel = g_panels[i];
        if (panel.valid && panel.attached && panel.anchor && panel.entity)
        {
            if (ComputeAttachPose(panel.anchor, panel.attachDist, panel.attachHeight, x, y, z, qi, qj, qk, qr))
            {
                ApplyEntityTransform(panel.entity, x, y, z, qi, qj, qk, qr);
            }
        }
    }
    for (int i = 0; i < kMaxScreens; ++i)
    {
        auto& screen = g_screens[i];
        if (screen.valid && screen.attached && screen.anchor && screen.entity)
        {
            if (ComputeAttachPose(screen.anchor, screen.attachDist, screen.attachHeight, x, y, z, qi, qj, qk, qr))
            {
                ApplyEntityTransform(screen.entity, x, y, z, qi, qj, qk, qr);
            }
        }
    }
}

void CallVirtualCameraEnable(RED4ext::ent::VirtualCameraComponent* vcam, bool enabled, bool forceSubmit = false)
{
    if (!vcam)
    {
        return;
    }
    const bool wasEnabled = vcam->isEnabled;
    if (enabled)
    {
        vcam->isEnabled = true;
        if (!wasEnabled || forceSubmit)
        {
            using Fn = void (*)(void*);
            if (auto* slot48 = FindVtableSlot(vcam, 48))
            {
                reinterpret_cast<Fn>(slot48)(vcam);
            }
        }
    }
    else
    {
        vcam->isEnabled = false;
        if (wasEnabled)
        {
            using Fn = void (*)(void*);
            if (auto* slot50 = FindVtableSlot(vcam, 50))
            {
                reinterpret_cast<Fn>(slot50)(vcam);
            }
        }
    }
}

void CallRttToggle(RED4ext::ent::RenderToTextureCameraComponent* rtt, bool enabled)
{
    if (!rtt)
    {
        return;
    }
    rtt->isEnabled = enabled;
    using Fn = void (*)(void*, int);
    if (auto* slot60 = FindVtableSlot(rtt, 60))
    {
        reinterpret_cast<Fn>(slot60)(rtt, enabled ? 1 : 0);
    }
}

// Moves a mesh component vertically by dz through the engine's placed-component transform call.
// (isEnabled flags and visualScale writes alone did not hide an already-created hologram mesh.)
// NOTE: ent::IPlacedComponent::SetTransform writes the component's LOCAL transform (bound components
// derive worldTransform = entity root transform + local). Hide = local.z - 5000, show = + 5000.
void OffsetMeshAway(RED4ext::ent::MeshComponent* mesh, float dz);

// Turns a panel off and ALSO gets its hologram mesh out of the world. Without the move-away,
// ClearSlot/Respawn/Stop left the old blank mesh rendered in place (coplanar with a newly spawned
// panel at the same pose -> z-fighting black triangles: the Respawn "tearing" artifact).
void DisablePanelLocked(Panel& panel)
{
    if (!panel.valid)
    {
        return;
    }
    CallRttToggle(panel.rtt, false);
    CallVirtualCameraEnable(panel.vcam, false);
    if (panel.mesh)
    {
        if (!panel.meshMovedAway)
        {
            OffsetMeshAway(panel.mesh, -5000.0f);
            panel.meshMovedAway = true;
        }
        panel.mesh->isEnabled = false;
    }
    if (panel.widget)
    {
        panel.widget->isEnabled = false;
    }
    panel.active = false;
}

void OffsetMeshAway(RED4ext::ent::MeshComponent* mesh, float dz)
{
    if (!mesh || !g_setTransform)
    {
        return;
    }
    auto* placed = reinterpret_cast<RED4ext::ent::IPlacedComponent*>(mesh);
    RED4ext::WorldTransform transform = placed->localTransform;
    const auto pos = transform.Position.AsVector3();
    transform.Position = RED4ext::WorldPosition(RED4ext::Vector4{pos.X, pos.Y, pos.Z + dz, 1.0f});
    g_setTransform(placed, transform);
}

// Applies the visual display state of a panel without touching its virtual camera / RTT.
// A hidden display is hidden in two ways: component flags are turned off (widget stops drawing),
// and the mesh is shrunk to a microscopic scale - toggling entMeshComponent.isEnabled alone left
// the hologram mesh visible (a blank panel silhouette).
void ApplyDisplayLocked(Panel& panel)
{
    if (panel.mesh)
    {
        if (panel.displayEnabled)
        {
            if (panel.meshMovedAway)
            {
                OffsetMeshAway(panel.mesh, 5000.0f);
                panel.meshMovedAway = false;
            }
            panel.mesh->isEnabled = panel.active;
            if (panel.hasDesiredScale)
            {
                panel.mesh->visualScale = panel.desiredScale;
            }
        }
        else
        {
            if (!panel.meshMovedAway)
            {
                OffsetMeshAway(panel.mesh, -5000.0f);
                panel.meshMovedAway = true;
            }
            panel.mesh->isEnabled = false;
            panel.mesh->visualScale = RED4ext::Vector3{0.00001f, 0.00001f, 0.00001f};
        }
    }
    if (panel.widget)
    {
        panel.widget->isEnabled = panel.active && panel.displayEnabled;
    }
}

void SetPanelRenderEnabledLocked(Panel& panel, bool enabled)
{
    if (!panel.valid)
    {
        return;
    }
    if (enabled)
    {
        if (panel.active && panel.rtt && panel.rtt->isEnabled)
        {
            ApplyDisplayLocked(panel);
            return;
        }
        CallVirtualCameraEnable(panel.vcam, true);
        CallRttToggle(panel.rtt, true);
        panel.active = true;
        ApplyDisplayLocked(panel);
    }
    else
    {
        DisablePanelLocked(panel);
    }
}

std::string AttachPanelToAnchor(int slot, RED4ext::ent::Entity* anchor, float dist, float heightDelta, bool hideDisplay)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!anchor)
    {
        return "BAD_TARGET";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "ATTACH_NO_PANEL";
    }
    panel.attached = true;
    panel.anchor = anchor;
    panel.attachDist = dist;
    panel.attachHeight = heightDelta;
    if (hideDisplay && panel.displayEnabled && panel.mesh)
    {
        const auto& scale = panel.mesh->visualScale;
        if (scale.X > 0.001f && scale.Z > 0.001f)
        {
            panel.desiredScale = scale;
            panel.hasDesiredScale = true;
        }
        panel.displayEnabled = false;
        ApplyDisplayLocked(panel);
    }
    float x = 0.0f, y = 0.0f, z = 0.0f, qi = 0.0f, qj = 0.0f, qk = 0.0f, qr = 1.0f;
    if (ComputeAttachPose(anchor, dist, heightDelta, x, y, z, qi, qj, qk, qr))
    {
        ApplyEntityTransform(panel.entity, x, y, z, qi, qj, qk, qr);
    }
    std::ostringstream out;
    out << "ATTACHED_PANEL slot=" << panel.slotKey << " dist=" << dist << " heightDelta=" << heightDelta
        << " hideDisplay=" << (hideDisplay ? 1 : 0);
    return out.str();
}

std::string DetachPanelAttach(int slot)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "DETACH_NO_PANEL";
    }
    panel.attached = false;
    panel.anchor = nullptr;
    return std::string("DETACHED_PANEL slot=") + panel.slotKey;
}

std::string AttachScreenToAnchor(int index, RED4ext::ent::Entity* anchor, float dist, float heightDelta)
{
    if (index < 0 || index >= kMaxScreens)
    {
        return "BAD_SCREEN";
    }
    if (!anchor)
    {
        return "BAD_TARGET";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& screen = g_screens[index];
    if (!screen.valid)
    {
        return "ATTACH_NO_SCREEN";
    }
    screen.attached = true;
    screen.anchor = anchor;
    screen.attachDist = dist;
    screen.attachHeight = heightDelta;
    float x = 0.0f, y = 0.0f, z = 0.0f, qi = 0.0f, qj = 0.0f, qk = 0.0f, qr = 1.0f;
    if (ComputeAttachPose(anchor, dist, heightDelta, x, y, z, qi, qj, qk, qr))
    {
        ApplyEntityTransform(screen.entity, x, y, z, qi, qj, qk, qr);
    }
    std::ostringstream out;
    out << "ATTACHED_SCREEN index=" << index << " dist=" << dist << " heightDelta=" << heightDelta;
    return out.str();
}

std::string DetachScreenAttach(int index)
{
    if (index < 0 || index >= kMaxScreens)
    {
        return "BAD_SCREEN";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& screen = g_screens[index];
    if (!screen.valid)
    {
        return "DETACH_NO_SCREEN";
    }
    screen.attached = false;
    screen.anchor = nullptr;
    return std::string("DETACHED_SCREEN index=") + std::to_string(index);
}

int MatchActiveSlot(void* ptr, std::atomic<void*> (&slots)[4])
{
    if (!ptr)
    {
        return -1;
    }
    const uintptr_t value = reinterpret_cast<uintptr_t>(ptr);
    for (int i = 0; i < 4; ++i)
    {
        const uintptr_t base = reinterpret_cast<uintptr_t>(slots[i].load(std::memory_order_relaxed));
        if (!base)
        {
            continue;
        }
        const intptr_t diff = static_cast<intptr_t>(value - base);
        if (diff == 0 || diff == 0x120 || diff == -0x120)
        {
            return i;
        }
    }
    return -1;
}

using SimpleComponentFn = void (*)(void*);
SimpleComponentFn g_rttTickOrig = nullptr;
void* g_rttTickTarget = nullptr;
using RttSubmitFn = uint64_t (*)(void*);
RttSubmitFn g_rttSubmitOrig = nullptr;
void* g_rttSubmitTarget = nullptr;
SimpleComponentFn g_camSubmitOrig = nullptr;
void* g_camSubmitTarget = nullptr;

void HookRttTick(void* subobject)
{
    g_rttTickCalls.fetch_add(1, std::memory_order_relaxed);
    UpdateAttachments();
    const int slot = MatchActiveSlot(subobject, g_rttSlots);
    if (slot >= 0)
    {
        g_tickOurs[slot].fetch_add(1, std::memory_order_relaxed);
        if (!g_firstTickLogged[slot].exchange(true, std::memory_order_relaxed))
        {
            LogToFile("hook", std::string("FIRST_RTT_TICK slot=") + SlotName(slot));
        }
    }
    if (g_rttTickOrig)
    {
        g_rttTickOrig(subobject);
    }
}

uint64_t HookRttSubmit(void* component)
{
    g_rttSubmitCalls.fetch_add(1, std::memory_order_relaxed);
    const int slot = MatchActiveSlot(component, g_rttSlots);
    if (slot >= 0)
    {
        g_submitOurs[slot].fetch_add(1, std::memory_order_relaxed);
        if (!g_firstSubmitLogged[slot].exchange(true, std::memory_order_relaxed))
        {
            LogToFile("hook", std::string("FIRST_RTT_SUBMIT slot=") + SlotName(slot));
        }
    }
    return g_rttSubmitOrig ? g_rttSubmitOrig(component) : 0;
}

void HookCamSubmit(void* component)
{
    g_camSubmitCalls.fetch_add(1, std::memory_order_relaxed);
    const int slot = MatchActiveSlot(component, g_vcamSlots);
    if (slot >= 0)
    {
        g_camOurs[slot].fetch_add(1, std::memory_order_relaxed);
        if (!g_firstCamLogged[slot].exchange(true, std::memory_order_relaxed))
        {
            LogToFile("hook", std::string("FIRST_VCAM_SUBMIT slot=") + SlotName(slot));
        }
    }
    if (g_camSubmitOrig)
    {
        g_camSubmitOrig(component);
    }
}

void SanitizePanelEntity(RED4ext::ent::Entity* entity, RED4ext::ent::RenderToTextureCameraComponent* rtt,
                         RED4ext::ent::VirtualCameraComponent* vcam, RED4ext::WorldWidgetComponent* widget,
                         RED4ext::ent::MeshComponent* mesh, uint32_t& disabledExtraOut)
{
    disabledExtraOut = 0;
    if (!entity)
    {
        return;
    }
    for (uint32_t i = 0; i < entity->components.Size(); ++i)
    {
        auto* comp = entity->components[i].GetPtr();
        if (!comp || comp == reinterpret_cast<RED4ext::ent::IComponent*>(entity->transformComponent))
        {
            continue;
        }
        const bool keep = comp == reinterpret_cast<RED4ext::ent::IComponent*>(rtt) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(vcam) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(widget) ||
                          comp == reinterpret_cast<RED4ext::ent::IComponent*>(mesh);
        if (!keep && comp->isEnabled)
        {
            comp->isEnabled = false;
            ++disabledExtraOut;
        }
    }
}

void CapturePanel(RED4ext::ent::Entity* entity)
{
    if (!entity)
    {
        return;
    }

    RED4ext::ent::RenderToTextureCameraComponent* rtt = nullptr;
    RED4ext::ent::VirtualCameraComponent* vcam = nullptr;
    RED4ext::WorldWidgetComponent* widget = nullptr;
    RED4ext::ent::MeshComponent* mesh = nullptr;

    for (uint32_t i = 0; i < entity->components.Size(); ++i)
    {
        auto* comp = entity->components[i].GetPtr();
        if (!comp)
        {
            continue;
        }
        if (ComponentIsA<RED4ext::ent::RenderToTextureCameraComponent>(comp, "entRenderToTextureCameraComponent"))
        {
            rtt = reinterpret_cast<RED4ext::ent::RenderToTextureCameraComponent*>(comp);
        }
        else if (ComponentIsA<RED4ext::ent::VirtualCameraComponent>(comp, "entVirtualCameraComponent"))
        {
            vcam = reinterpret_cast<RED4ext::ent::VirtualCameraComponent*>(comp);
        }
        else if (ComponentIsA<RED4ext::WorldWidgetComponent>(comp, "WorldWidgetComponent"))
        {
            widget = reinterpret_cast<RED4ext::WorldWidgetComponent*>(comp);
        }
        else if (ComponentIsA<RED4ext::ent::MeshComponent>(comp, "entMeshComponent"))
        {
            if (!mesh)
            {
                mesh = reinterpret_cast<RED4ext::ent::MeshComponent*>(comp);
            }
        }
    }

    if (!rtt)
    {
        return;
    }

    const char* cameraName = rtt->virtualCameraName.ToString();

    // Screen-only probe entities use a camera name with the "liveview_cam_screen" prefix.
    // They are display-only: track them separately for pose control, never activate their RTT.
    constexpr const char* kScreenPrefix = "liveview_cam_screen";
    if (cameraName && std::strncmp(cameraName, kScreenPrefix, std::strlen(kScreenPrefix)) == 0)
    {
        if (!widget || !mesh)
        {
            LogToFile("capture", std::string("SCREEN_PARTIAL camera=") + cameraName);
            return;
        }
        uint32_t disabledScreenExtra = 0;
        SanitizePanelEntity(entity, rtt, vcam, widget, mesh, disabledScreenExtra);
        std::lock_guard<std::mutex> lock(g_mutex);
        int index = -1;
        for (int i = 0; i < kMaxScreens; ++i)
        {
            if (g_screens[i].valid && g_screens[i].entity == entity)
            {
                index = i;
                break;
            }
        }
        if (index < 0)
        {
            for (int i = 0; i < kMaxScreens; ++i)
            {
                if (!g_screens[i].valid)
                {
                    index = i;
                    break;
                }
            }
        }
        if (index < 0)
        {
            LogToFile("capture", std::string("SCREEN_NO_SLOT camera=") + cameraName);
            return;
        }
        auto& screen = g_screens[index];
        screen.valid = true;
        screen.entity = entity;
        screen.mesh = mesh;
        screen.widget = widget;
        std::ostringstream out;
        out << "SCREEN_CAPTURE index=" << index << " camera=" << cameraName << " entity=" << HexPtr(entity)
            << " mesh=" << HexPtr(mesh) << " widget=" << HexPtr(widget)
            << " disabledExtras=" << disabledScreenExtra;
        LogToFile("capture", out.str());
        return;
    }

    int slot = -1;
    std::string aspect;
    if (cameraName && std::strcmp(cameraName, "virtual_camera_portal") == 0)
    {
        // Diagnostic baseline: the shipped cut-portal template (asset only, no script).
        slot = 0;
        aspect = "ship";
    }
    else if (!ParseCameraName(cameraName, slot, aspect))
    {
        return;
    }

    if (!vcam || !widget || !mesh)
    {
        LogToFile("capture", std::string("PARTIAL slot=") + SlotName(slot) + " aspect=" + aspect +
                                 " camera=" + (cameraName ? cameraName : "?") + " rtt=1 vcam=" + (vcam ? "1" : "0") +
                                 " mesh=" + (mesh ? "1" : "0") + " widget=" + (widget ? "1" : "0"));
        return;
    }

    uint32_t disabledExtra = 0;
    SanitizePanelEntity(entity, rtt, vcam, widget, mesh, disabledExtra);

    std::string logLine;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto& panel = g_panels[slot];
        if (panel.valid)
        {
            DisablePanelLocked(panel);
        }
        panel = Panel{};
        panel.valid = true;
        panel.active = rtt->isEnabled != 0;
        panel.slot = slot;
        panel.slotKey = SlotName(slot);
        panel.aspectKey = aspect;
        panel.entity = entity;
        panel.rtt = rtt;
        panel.vcam = vcam;
        panel.widget = widget;
        panel.mesh = mesh;
        g_rttSlots[slot].store(rtt, std::memory_order_relaxed);
        g_vcamSlots[slot].store(vcam, std::memory_order_relaxed);
        g_tickOurs[slot].store(0, std::memory_order_relaxed);
        g_submitOurs[slot].store(0, std::memory_order_relaxed);
        g_camOurs[slot].store(0, std::memory_order_relaxed);
        g_firstTickLogged[slot].store(false, std::memory_order_relaxed);
        g_firstSubmitLogged[slot].store(false, std::memory_order_relaxed);
        g_firstCamLogged[slot].store(false, std::memory_order_relaxed);
        ++g_captureCount;

        // Apply spawn-time overrides queued before capture (width/height/fov).
        if (g_pending[slot].hasSize)
        {
            panel.mesh->visualScale =
                RED4ext::Vector3{g_pending[slot].width, 1.0f, g_pending[slot].height};
            panel.desiredScale = panel.mesh->visualScale;
            panel.hasDesiredScale = true;
            panel.widget->sceneWidgetProperties.projectionPlaneSize =
                RED4ext::Vector2{1.0f, g_pending[slot].height / g_pending[slot].width};
        }
        if (g_pending[slot].hasFov)
        {
            panel.rtt->fov = g_pending[slot].fov;
            panel.vcam->fov = g_pending[slot].fov;
        }
        g_pending[slot] = PendingProps{};

        // Auto-activate on capture: API callers need no polling helper.
        SetPanelRenderEnabledLocked(panel, true);

        std::ostringstream out;
        out << "CAPTURE slot=" << panel.slotKey << " aspect=" << panel.aspectKey
            << " entity=" << HexPtr(entity) << " rtt=" << HexPtr(rtt) << " vcam=" << HexPtr(vcam)
            << " mesh=" << HexPtr(mesh) << " widget=" << HexPtr(widget) << " camera=" << cameraName
            << " entityTemplate=" << HexU64(entity->templatePath.hash)
            << " rttDynamic=" << HexU64(rtt->dynamicTextureRes.path.hash)
            << " rttRes=" << rtt->resolutionWidth << "x" << rtt->resolutionHeight
            << " vcamRes=" << vcam->resolutionWidth << "x" << vcam->resolutionHeight
            << " fov=" << rtt->fov << "/" << vcam->fov << " rttOn=" << (rtt->isEnabled ? 1 : 0)
            << " vcamOn=" << (vcam->isEnabled ? 1 : 0) << " meshOn=" << (mesh->isEnabled ? 1 : 0)
            << " widgetOn=" << (widget->isEnabled ? 1 : 0) << " disabledExtras=" << disabledExtra;
        logLine = out.str();
    }
    LogToFile("capture", logLine);
}

bool OnAssemble(RED4ext::ent::Entity* entity, uintptr_t context)
{
    const bool result = g_assembleOriginal ? g_assembleOriginal(entity, context) : false;
    if (entity)
    {
        CapturePanel(entity);
    }
    return result;
}

bool InstallHooks(const RED4ext::v1::Sdk* sdk, RED4ext::v1::PluginHandle handle)
{
    if (!sdk || !sdk->hooking)
    {
        LogToFile("install", "INSTALL_FAIL no hooking interface");
        return false;
    }
    if (g_hooked)
    {
        return true;
    }

    auto assemble = RED4ext::UniversalRelocBase::Resolve(kAssembleHash);
    if (!assemble)
    {
        LogToFile("install", "INSTALL_FAIL Entity::Assemble hash not resolved");
        return false;
    }
    if (!sdk->hooking->Attach(handle, reinterpret_cast<void*>(assemble), reinterpret_cast<void*>(&OnAssemble),
                              reinterpret_cast<void**>(&g_assembleOriginal)))
    {
        LogToFile("install", "INSTALL_FAIL Entity::Assemble attach returned false");
        return false;
    }
    g_assembleTarget = reinterpret_cast<void*>(assemble);

    auto setTransform = RED4ext::UniversalRelocBase::Resolve(kSetTransformHash);
    g_setTransform = reinterpret_cast<SetTransformFn>(setTransform);

    const uintptr_t moduleBase = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    auto attachRva = [&](uintptr_t rva, void* detour, void** original, void** targetOut, const char* label)
    {
        void* target = reinterpret_cast<void*>(moduleBase + rva);
        if (sdk->hooking->Attach(handle, target, detour, original))
        {
            *targetOut = target;
            LogToFile("install", std::string("HOOK_OK ") + label + " target=" + HexPtr(target));
        }
        else
        {
            LogToFile("install", std::string("HOOK_FAIL ") + label + " target=" + HexPtr(target));
        }
    };
    attachRva(0x179c490, reinterpret_cast<void*>(&HookRttTick),
              reinterpret_cast<void**>(&g_rttTickOrig), &g_rttTickTarget, "RttTick");
    attachRva(0x179e140, reinterpret_cast<void*>(&HookRttSubmit),
              reinterpret_cast<void**>(&g_rttSubmitOrig), &g_rttSubmitTarget, "RttSubmit");
    attachRva(0x16d58b0, reinterpret_cast<void*>(&HookCamSubmit),
              reinterpret_cast<void**>(&g_camSubmitOrig), &g_camSubmitTarget, "VcamSubmit");

    g_hooked = true;
    LogToFile("install", std::string("INSTALL_OK assemble=") + HexPtr(g_assembleTarget) +
                             " setTransform=" + HexPtr(reinterpret_cast<void*>(setTransform)));
    return true;
}

void UninstallHooks(const RED4ext::v1::Sdk* sdk, RED4ext::v1::PluginHandle handle)
{
    if (sdk && sdk->hooking)
    {
        if (g_hooked && g_assembleTarget)
        {
            sdk->hooking->Detach(handle, g_assembleTarget);
        }
        if (g_rttTickTarget)
        {
            sdk->hooking->Detach(handle, g_rttTickTarget);
        }
        if (g_rttSubmitTarget)
        {
            sdk->hooking->Detach(handle, g_rttSubmitTarget);
        }
        if (g_camSubmitTarget)
        {
            sdk->hooking->Detach(handle, g_camSubmitTarget);
        }
    }
    g_assembleTarget = nullptr;
    g_assembleOriginal = nullptr;
    g_rttTickTarget = nullptr;
    g_rttTickOrig = nullptr;
    g_rttSubmitTarget = nullptr;
    g_rttSubmitOrig = nullptr;
    g_camSubmitTarget = nullptr;
    g_camSubmitOrig = nullptr;
    g_hooked = false;
}

std::string PanelInfoLocked(const Panel& panel, int slotIndex)
{
    std::ostringstream out;
    const char* slotLabel = panel.valid ? panel.slotKey.c_str() : SlotName(slotIndex);
    const char* aspectLabel = panel.valid ? panel.aspectKey.c_str() : "-";
    out << "slot=" << slotLabel << " aspect=" << aspectLabel << " valid=" << (panel.valid ? 1 : 0)
        << " active=" << (panel.active ? 1 : 0);
    if (!panel.valid)
    {
        return out.str();
    }

    auto* entity = panel.entity;
    out << " entity=" << HexPtr(entity) << " rtt=" << HexPtr(panel.rtt) << " vcam=" << HexPtr(panel.vcam)
        << " mesh=" << HexPtr(panel.mesh) << " widget=" << HexPtr(panel.widget);
    uint64_t dynLoaded = 0, dynAux = 0, dynNext = 0;
    std::memcpy(&dynLoaded, reinterpret_cast<const uint8_t*>(panel.rtt) + 0x1E8, 8);
    std::memcpy(&dynAux, reinterpret_cast<const uint8_t*>(panel.rtt) + 0x1F0, 8);
    std::memcpy(&dynNext, reinterpret_cast<const uint8_t*>(panel.rtt) + 0x1F8, 8);
    out << " dynLoaded=" << HexU64(dynLoaded) << " dynAux=" << HexU64(dynAux) << " dynNext=" << HexU64(dynNext)
        << " tickOurs=" << g_tickOurs[slotIndex].load(std::memory_order_relaxed)
        << " submitOurs=" << g_submitOurs[slotIndex].load(std::memory_order_relaxed)
        << " camOurs=" << g_camOurs[slotIndex].load(std::memory_order_relaxed);

    const char* camName = panel.rtt->virtualCameraName.ToString();
    const char* vcamName = panel.vcam->virtualCameraName.ToString();
    auto* binding = panel.widget->meshTargetBinding.GetPtr();
    const char* bindName = binding && binding->bindName.ToString() ? binding->bindName.ToString() : "?";
    out << " bindPtr=" << HexPtr(binding) << " bindEnabled=" << (binding && binding->enabled ? 1 : 0)
        << " bindName=" << bindName;
    out << " camName=" << (camName ? camName : "?") << " vcamName=" << (vcamName ? vcamName : "?")
        << " dynPath=" << HexU64(panel.rtt->dynamicTextureRes.path.hash)
        << " rttRes=" << panel.rtt->resolutionWidth << "x" << panel.rtt->resolutionHeight
        << " vcamRes=" << panel.vcam->resolutionWidth << "x" << panel.vcam->resolutionHeight
        << " rttFov=" << panel.rtt->fov << " vcamFov=" << panel.vcam->fov
        << " rttOn=" << (panel.rtt->isEnabled ? 1 : 0) << " vcamOn=" << (panel.vcam->isEnabled ? 1 : 0)
        << " meshOn=" << (panel.mesh->isEnabled ? 1 : 0) << " widgetOn=" << (panel.widget->isEnabled ? 1 : 0)
        << " rttMode=" << static_cast<int>(panel.rtt->renderingMode)
        << " rttQuality=" << static_cast<int>(panel.rtt->renderingQuality)
        << " renderFreq=" << panel.rtt->renderFrequency << " streamDist=" << panel.rtt->streamingDistance
        << " meshScale=(" << panel.mesh->visualScale.X << "," << panel.mesh->visualScale.Y << ","
        << panel.mesh->visualScale.Z << ")"
        << " projPlane=(" << panel.widget->sceneWidgetProperties.projectionPlaneSize.X << ","
        << panel.widget->sceneWidgetProperties.projectionPlaneSize.Y << ")"
        << " areaMul=" << panel.widget->screenAreaMultiplier
        << " widgetResPath=" << HexU64(panel.widget->widgetResource.path.hash);

    if (entity && entity->transformComponent)
    {
        const auto p = entity->transformComponent->worldTransform.Position.AsVector3();
        const auto& q = entity->transformComponent->worldTransform.Orientation;
        out << " rootPos=(" << p.X << "," << p.Y << "," << p.Z << ") rootQ=(" << q.i << "," << q.j << "," << q.k
            << "," << q.r << ")";
    }
    if (panel.rtt)
    {
        const auto p = panel.rtt->worldTransform.Position.AsVector3();
        out << " rttWorldPos=(" << p.X << "," << p.Y << "," << p.Z << ")";
    }
    return out.str();
}

std::string Status()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    std::ostringstream out;
    out << "hook=" << (g_hooked ? 1 : 0) << " captures=" << g_captureCount << " activates=" << g_activateCount
        << " poses=" << g_poseCount << " tickCalls=" << g_rttTickCalls.load(std::memory_order_relaxed)
        << " submitCalls=" << g_rttSubmitCalls.load(std::memory_order_relaxed)
        << " camCalls=" << g_camSubmitCalls.load(std::memory_order_relaxed);
    for (int i = 0; i < 4; ++i)
    {
        const auto& panel = g_panels[i];
        out << " | [" << SlotName(i) << "] valid=" << (panel.valid ? 1 : 0) << " active=" << (panel.active ? 1 : 0)
            << " aspect=" << (panel.valid ? panel.aspectKey : "-");
    }
    return out.str();
}

std::string PanelInfo(int slot)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    return PanelInfoLocked(g_panels[slot], slot);
}

std::string Activate(int slot, int enabled)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return std::string("ACTIVATE_NO_PANEL slot=") + SlotName(slot);
    }
    SetPanelRenderEnabledLocked(panel, enabled != 0);
    ++g_activateCount;
    std::ostringstream out;
    out << "ACTIVATE slot=" << panel.slotKey << " enabled=" << (enabled ? 1 : 0) << " " << PanelInfoLocked(panel, panel.slot);
    return out.str();
}

std::string SetPose(int slot, float x, float y, float z, float qi, float qj, float qk, float qr)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "POSE_NO_PANEL";
    }
    const bool moved = ApplyRootTransform(panel, x, y, z, qi, qj, qk, qr);
    ++g_poseCount;
    std::ostringstream out;
    out << "POSE slot=" << panel.slotKey << " moved=" << (moved ? 1 : 0) << " requested=(" << x << "," << y << "," << z
        << ") q=(" << qi << "," << qj << "," << qk << "," << qr << ")";
    auto* entity = panel.entity;
    if (entity && entity->transformComponent)
    {
        const auto p = entity->transformComponent->worldTransform.Position.AsVector3();
        out << " rootPos=(" << p.X << "," << p.Y << "," << p.Z << ")";
    }
    if (panel.rtt)
    {
        const auto p = panel.rtt->worldTransform.Position.AsVector3();
        out << " rttWorldPos=(" << p.X << "," << p.Y << "," << p.Z << ")";
    }
    return out.str();
}

std::string SetScreenPose(int index, float x, float y, float z, float qi, float qj, float qk, float qr)
{
    if (index < 0 || index >= kMaxScreens)
    {
        return "BAD_SCREEN";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& screen = g_screens[index];
    if (!screen.valid)
    {
        return std::string("NO_SCREEN index=") + std::to_string(index);
    }
    Panel temp;
    temp.entity = screen.entity;
    const bool moved = ApplyRootTransform(temp, x, y, z, qi, qj, qk, qr);
    std::ostringstream out;
    out << "SCREEN_POSE index=" << index << " moved=" << (moved ? 1 : 0) << " requested=(" << x << "," << y << "," << z
        << ") q=(" << qi << "," << qj << "," << qk << "," << qr << ")";
    auto* entity = screen.entity;
    if (entity && entity->transformComponent)
    {
        const auto pos = entity->transformComponent->worldTransform.Position.AsVector3();
        out << " rootPos=(" << pos.X << "," << pos.Y << "," << pos.Z << ")";
    }
    return out.str();
}

std::string ScreenInfo(int index)
{
    if (index < 0 || index >= kMaxScreens)
    {
        return "BAD_SCREEN";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    int count = 0;
    for (int i = 0; i < kMaxScreens; ++i)
    {
        if (g_screens[i].valid)
        {
            ++count;
        }
    }
    auto& screen = g_screens[index];
    std::ostringstream out;
    out << "screens=" << count << " index=" << index << " valid=" << (screen.valid ? 1 : 0);
    if (screen.valid)
    {
        auto* entity = screen.entity;
        out << " entity=" << HexPtr(entity);
        if (entity && entity->transformComponent)
        {
            const auto pos = entity->transformComponent->worldTransform.Position.AsVector3();
            out << " pos=(" << pos.X << "," << pos.Y << "," << pos.Z << ")";
        }
    }
    return out.str();
}

std::string SetSize(int slot, float width, float height)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!(width > 0.05f && height > 0.05f && width < 100.0f && height < 100.0f))
    {
        return "SIZE_INVALID";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "SIZE_NO_PANEL";
    }
    panel.desiredScale = RED4ext::Vector3{width, 1.0f, height};
    panel.hasDesiredScale = true;
    if (panel.displayEnabled)
    {
        panel.mesh->visualScale = panel.desiredScale;
    }
    panel.widget->sceneWidgetProperties.projectionPlaneSize = RED4ext::Vector2{1.0f, height / width};
    std::ostringstream out;
    out << "SIZE slot=" << panel.slotKey << " width=" << width << " height=" << height
        << " aspect=" << (width / height) << " meshScale=(" << panel.mesh->visualScale.X << ","
        << panel.mesh->visualScale.Y << "," << panel.mesh->visualScale.Z << ") projPlane=("
        << panel.widget->sceneWidgetProperties.projectionPlaneSize.X << ","
        << panel.widget->sceneWidgetProperties.projectionPlaneSize.Y << ")";
    return out.str();
}

std::string SetFov(int slot, float fov)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!(fov >= 20.0f && fov <= 140.0f))
    {
        return "FOV_INVALID range=20..140";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "FOV_NO_PANEL";
    }
    panel.rtt->fov = fov;
    panel.vcam->fov = fov;
    std::ostringstream out;
    out << "FOV slot=" << panel.slotKey << " value=" << fov << " rttFov=" << panel.rtt->fov
        << " vcamFov=" << panel.vcam->fov;
    return out.str();
}

std::string SetProjection(int slot, float x, float y)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!(x > 0.0f && y > 0.0f && x < 100.0f && y < 100.0f))
    {
        return "PROJECTION_INVALID";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "PROJECTION_NO_PANEL";
    }
    panel.widget->sceneWidgetProperties.projectionPlaneSize = RED4ext::Vector2{x, y};
    std::ostringstream out;
    out << "PROJECTION slot=" << panel.slotKey << " value=("
        << panel.widget->sceneWidgetProperties.projectionPlaneSize.X << ","
        << panel.widget->sceneWidgetProperties.projectionPlaneSize.Y << ")";
    return out.str();
}

std::string SetAreaMultiplier(int slot, float value)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!(value > 0.0f && value <= 16.0f))
    {
        return "AREA_INVALID";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "AREA_NO_PANEL";
    }
    panel.widget->screenAreaMultiplier = value;
    std::ostringstream out;
    out << "AREA slot=" << panel.slotKey << " multiplier=" << panel.widget->screenAreaMultiplier;
    return out.str();
}

std::string SetDisplay(int slot, bool enabled)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "DISPLAY_NO_PANEL";
    }
    if (!enabled && panel.displayEnabled && panel.mesh)
    {
        const auto& s = panel.mesh->visualScale;
        if (s.X > 0.001f && s.Z > 0.001f)
        {
            panel.desiredScale = s;
            panel.hasDesiredScale = true;
        }
    }
    panel.displayEnabled = enabled;
    ApplyDisplayLocked(panel);
    std::ostringstream out;
    out << "DISPLAY slot=" << panel.slotKey << " displayEnabled=" << (enabled ? 1 : 0)
        << " active=" << (panel.active ? 1 : 0) << " meshOn=" << (panel.mesh && panel.mesh->isEnabled ? 1 : 0)
        << " widgetOn=" << (panel.widget && panel.widget->isEnabled ? 1 : 0)
        << " rttOn=" << (panel.rtt && panel.rtt->isEnabled ? 1 : 0)
        << " meshScale=(" << (panel.mesh ? panel.mesh->visualScale.X : 0.0f) << ","
        << (panel.mesh ? panel.mesh->visualScale.Z : 0.0f) << ")"
        << " meshLocalZ=" << (panel.mesh ? reinterpret_cast<RED4ext::ent::IPlacedComponent*>(panel.mesh)->localTransform.Position.AsVector3().Z : 0.0f)
        << " meshWorldZ=" << (panel.mesh ? panel.mesh->worldTransform.Position.AsVector3().Z : 0.0f);
    return out.str();
}

// Spawns an entity template through CET's exEntitySpawner RTTI type (registered by CET at
// startup: class "exEntitySpawner", static function Spawn(raRef:CResource, WorldTransform,
// CName appearance, TweakDBID record) -> entEntityID). Spawn is asynchronous; Entity::Assemble
// fires a moment later and our capture hook picks the entity up.
std::string SpawnEntityViaCet(const std::string& path, const RED4ext::WorldTransform& transform,
                              const std::string& appearance)
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    if (!rtti)
    {
        return "SPAWN_FAILED no_rtti";
    }
    auto* cls = rtti->GetClass("exEntitySpawner");
    if (!cls)
    {
        return "SPAWN_FAILED no_exEntitySpawner (CET required)";
    }
    auto* fn = cls->GetFunction("Spawn");
    if (!fn)
    {
        return "SPAWN_FAILED no_Spawn_function";
    }

    RED4ext::CName entityPath(path.c_str());
    RED4ext::CName appearanceName(appearance.empty() ? "default" : appearance.c_str());
    RED4ext::TweakDBID record{};
    RED4ext::WorldTransform localTransform = transform;
    uint32_t entityId = 0;

    RED4ext::StackArgs_t args;
    args.emplace_back(nullptr, &entityPath);
    args.emplace_back(nullptr, &localTransform);
    args.emplace_back(nullptr, &appearanceName);
    args.emplace_back(nullptr, &record);

    const bool ok = RED4ext::ExecuteFunction(cls, fn, &entityId, args);
    std::ostringstream out;
    if (!ok)
    {
        out << "SPAWN_FAILED execute_false path=" << path;
        return out.str();
    }
    out << "SPAWNED path=" << path << " appearance=" << appearanceName.ToString() << " id=" << entityId;
    return out.str();
}

// Replaces the rig in `slot` with another aspect preset at the slot's current entity pose.
std::string RespawnSlotWithKey(int slot, const std::string& aspectKey)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    if (!IsKnownAspect(aspectKey))
    {
        return "BAD_ASPECT";
    }
    RED4ext::WorldTransform pose{};
    bool havePose = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto& panel = g_panels[slot];
        if (panel.valid && panel.entity && panel.entity->transformComponent)
        {
            pose = panel.entity->transformComponent->worldTransform;
            havePose = true;
            DisablePanelLocked(panel);
        }
        panel = Panel{};
        g_rttSlots[slot].store(nullptr, std::memory_order_relaxed);
        g_vcamSlots[slot].store(nullptr, std::memory_order_relaxed);
    }
    if (!havePose)
    {
        return "REPLACE_NO_PANEL";
    }
    const std::string path =
        std::string("base\\liveview\\panels\\lv_") + SlotName(slot) + "_" + aspectKey + ".ent";
    return SpawnEntityViaCet(path, pose, "default");
}

// Projection preset helper: "aspect" -> (1, height/width); "square"/"portal" -> (1, 1);
// "tv" -> (1, 0.45).
std::string SetProjectionPreset(int slot, const std::string& mode)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "PROJECTION_NO_PANEL";
    }
    std::string lower = mode;
    for (auto& ch : lower)
    {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    float x = 1.0f;
    float y = 1.0f;
    if (lower == "aspect")
    {
        const RED4ext::Vector3& scale = panel.hasDesiredScale ? panel.desiredScale : panel.mesh->visualScale;
        y = (scale.X > 0.0001f) ? (scale.Z / scale.X) : 1.0f;
    }
    else if (lower == "square" || lower == "portal")
    {
        y = 1.0f;
    }
    else if (lower == "tv")
    {
        y = 0.45f;
    }
    else
    {
        return "BAD_PRESET (aspect|square|tv)";
    }
    panel.widget->sceneWidgetProperties.projectionPlaneSize = RED4ext::Vector2{x, y};
    std::ostringstream out;
    out << "PROJECTION_PRESET slot=" << panel.slotKey << " mode=" << lower << " value=(" << x << "," << y << ")";
    return out.str();
}

std::string ResetRuntime()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    for (int i = 0; i < 4; ++i)
    {
        g_panels[i] = Panel{};
        g_rttSlots[i].store(nullptr, std::memory_order_relaxed);
        g_vcamSlots[i].store(nullptr, std::memory_order_relaxed);
        g_tickOurs[i].store(0, std::memory_order_relaxed);
        g_submitOurs[i].store(0, std::memory_order_relaxed);
        g_camOurs[i].store(0, std::memory_order_relaxed);
        g_firstTickLogged[i].store(false, std::memory_order_relaxed);
        g_firstSubmitLogged[i].store(false, std::memory_order_relaxed);
        g_firstCamLogged[i].store(false, std::memory_order_relaxed);
    }
    for (auto& screen : g_screens)
    {
        screen = Screen{};
    }
    for (auto& pending : g_pending)
    {
        pending = PendingProps{};
    }
    return "RUNTIME_RESET";
}

std::string ClearSlot(int slot)
{
    if (slot < 0 || slot >= 4)
    {
        return "BAD_SLOT";
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_pending[slot] = PendingProps{};
    auto& panel = g_panels[slot];
    if (!panel.valid)
    {
        return "CLEAR_NO_PANEL";
    }
    const std::string key = panel.slotKey;
    const std::string aspect = panel.aspectKey;
    DisablePanelLocked(panel);
    panel = Panel{};
    g_rttSlots[slot].store(nullptr, std::memory_order_relaxed);
    g_vcamSlots[slot].store(nullptr, std::memory_order_relaxed);
    return "CLEARED slot=" + key + " aspect=" + aspect;
}

std::string ClearAll()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    int count = 0;
    for (int i = 0; i < 4; ++i)
    {
        g_pending[i] = PendingProps{};
        auto& panel = g_panels[i];
        if (panel.valid)
        {
            DisablePanelLocked(panel);
            panel = Panel{};
            ++count;
        }
        g_rttSlots[i].store(nullptr, std::memory_order_relaxed);
        g_vcamSlots[i].store(nullptr, std::memory_order_relaxed);
    }
    return "CLEARED_ALL count=" + std::to_string(count);
}

template <typename Fn>
void ReturnString(RED4ext::CString* aOut, Fn&& fn)
{
    const std::string text = fn();
    if (aOut)
    {
        RED4ext::CString result(text.c_str());
        *aOut = result;
    }
}

template <typename Fn>
void ReturnLoggedString(RED4ext::CString* aOut, const char* channel, Fn&& fn)
{
    const std::string text = fn();
    LogToFile(channel, text);
    if (aOut)
    {
        RED4ext::CString result(text.c_str());
        *aOut = result;
    }
}

void LiveView_Ping(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut, const RED4ext::rtti::IType*)
{
    std::ostringstream out;
    out << "LiveViewCore OK v" << kPluginVersion << " " << Status();
    ReturnString(aOut, [&] { return out.str(); });
}

void LiveView_Status(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut, const RED4ext::rtti::IType*)
{
    ReturnString(aOut, [] { return Status(); });
}

void LiveView_PanelInfo(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                        const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::GetParameter(aFrame, &slot);
    aFrame->code++;
    ReturnLoggedString(aOut, "panel", [&] { return PanelInfo(slot); });
}

void LiveView_Activate(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                       const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    int32_t enabled = 1;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &enabled);
    aFrame->code++;
    ReturnLoggedString(aOut, "activate", [&] { return Activate(slot, enabled); });
}

void LiveView_SetPose(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                      const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f, qi = 0.0f, qj = 0.0f, qk = 0.0f, qr = 1.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &x);
    RED4ext::GetParameter(aFrame, &y);
    RED4ext::GetParameter(aFrame, &z);
    RED4ext::GetParameter(aFrame, &qi);
    RED4ext::GetParameter(aFrame, &qj);
    RED4ext::GetParameter(aFrame, &qk);
    RED4ext::GetParameter(aFrame, &qr);
    aFrame->code++;
    ReturnString(aOut, [&] { return SetPose(slot, x, y, z, qi, qj, qk, qr); });
}

void LiveView_SetScreenPose(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                            const RED4ext::rtti::IType*)
{
    int32_t index = 0;
    float x = 0.0f, y = 0.0f, z = 0.0f, qi = 0.0f, qj = 0.0f, qk = 0.0f, qr = 1.0f;
    RED4ext::GetParameter(aFrame, &index);
    RED4ext::GetParameter(aFrame, &x);
    RED4ext::GetParameter(aFrame, &y);
    RED4ext::GetParameter(aFrame, &z);
    RED4ext::GetParameter(aFrame, &qi);
    RED4ext::GetParameter(aFrame, &qj);
    RED4ext::GetParameter(aFrame, &qk);
    RED4ext::GetParameter(aFrame, &qr);
    aFrame->code++;
    ReturnLoggedString(aOut, "screen", [&] { return SetScreenPose(index, x, y, z, qi, qj, qk, qr); });
}

void LiveView_ScreenInfo(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                         const RED4ext::rtti::IType*)
{
    int32_t index = 0;
    RED4ext::GetParameter(aFrame, &index);
    aFrame->code++;
    ReturnLoggedString(aOut, "screen", [&] { return ScreenInfo(index); });
}

void LiveView_SetSize(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                      const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float width = 0.0f, height = 0.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &width);
    RED4ext::GetParameter(aFrame, &height);
    aFrame->code++;
    ReturnLoggedString(aOut, "size", [&] { return SetSize(slot, width, height); });
}

void LiveView_SetFov(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                     const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float fov = 90.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &fov);
    aFrame->code++;
    ReturnLoggedString(aOut, "fov", [&] { return SetFov(slot, fov); });
}

void LiveView_SetProjection(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                            const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float x = 1.0f, y = 1.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &x);
    RED4ext::GetParameter(aFrame, &y);
    aFrame->code++;
    ReturnLoggedString(aOut, "projection", [&] { return SetProjection(slot, x, y); });
}

void LiveView_SetAreaMultiplier(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                                const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float value = 1.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &value);
    aFrame->code++;
    ReturnLoggedString(aOut, "area", [&] { return SetAreaMultiplier(slot, value); });
}

void LiveView_SetDisplay(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                         const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    int32_t enabled = 1;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &enabled);
    aFrame->code++;
    ReturnLoggedString(aOut, "display", [&] { return SetDisplay(slot, enabled != 0); });
}

void LiveView_Version(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                      const RED4ext::rtti::IType*)
{
    if (aOut)
    {
        RED4ext::CString result(kPluginVersion);
        *aOut = result;
    }
}

void LiveView_SlotCount(RED4ext::IScriptable*, RED4ext::CStackFrame*, int32_t* aOut, const RED4ext::rtti::IType*)
{
    if (aOut)
    {
        *aOut = 4;
    }
}

void LiveView_ScreenCount(RED4ext::IScriptable*, RED4ext::CStackFrame*, int32_t* aOut, const RED4ext::rtti::IType*)
{
    int32_t count = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        for (auto& screen : g_screens)
        {
            if (screen.valid)
            {
                ++count;
            }
        }
    }
    if (aOut)
    {
        *aOut = count;
    }
}

void LiveView_SpawnEntity(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                          const RED4ext::rtti::IType*)
{
    RED4ext::CString path;
    RED4ext::WorldTransform transform{};
    RED4ext::CString appearance;
    RED4ext::GetParameter(aFrame, &path);
    RED4ext::GetParameter(aFrame, &transform);
    RED4ext::GetParameter(aFrame, &appearance);
    aFrame->code++;
    const std::string result = SpawnEntityViaCet(path.c_str(), transform, appearance.c_str());
    LogToFile("api", "SPAWN_ENTITY " + result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_QueueSpawnProps(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                              const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    float width = 0.0f;
    float height = 0.0f;
    float fov = 0.0f;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &width);
    RED4ext::GetParameter(aFrame, &height);
    RED4ext::GetParameter(aFrame, &fov);
    aFrame->code++;
    std::string result;
    if (slot < 0 || slot >= 4)
    {
        result = "BAD_SLOT";
    }
    else
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        auto& pending = g_pending[slot];
        if (width > 0.05f && height > 0.05f)
        {
            pending.hasSize = true;
            pending.width = width;
            pending.height = height;
        }
        if (fov >= 20.0f && fov <= 140.0f)
        {
            pending.hasFov = true;
            pending.fov = fov;
        }
        std::ostringstream out;
        out << "QUEUE_PROPS slot=" << SlotName(slot) << " width=" << pending.width << " height=" << pending.height
            << " fov=" << pending.fov;
        result = out.str();
    }
    LogToFile("api", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_RespawnSlot(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                          const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::CString aspectKey;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &aspectKey);
    aFrame->code++;
    const std::string result = RespawnSlotWithKey(slot, aspectKey.c_str());
    LogToFile("api", "RESPAWN_SLOT " + result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_SetProjectionPreset(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                                  const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::CString mode;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &mode);
    aFrame->code++;
    const std::string result = SetProjectionPreset(slot, mode.c_str());
    LogToFile("projection", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_AttachPanel(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                          const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::Handle<RED4ext::IScriptable> target;
    float dist = 4.0f;
    float heightDelta = 0.0f;
    int32_t hideDisplay = 1;
    RED4ext::GetParameter(aFrame, &slot);
    RED4ext::GetParameter(aFrame, &target);
    RED4ext::GetParameter(aFrame, &dist);
    RED4ext::GetParameter(aFrame, &heightDelta);
    RED4ext::GetParameter(aFrame, &hideDisplay);
    aFrame->code++;
    auto* anchor = target ? reinterpret_cast<RED4ext::ent::Entity*>(target.GetPtr()) : nullptr;
    const std::string result = AttachPanelToAnchor(slot, anchor, dist, heightDelta, hideDisplay != 0);
    LogToFile("attach", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_DetachPanel(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                          const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::GetParameter(aFrame, &slot);
    aFrame->code++;
    const std::string result = DetachPanelAttach(slot);
    LogToFile("attach", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_AttachScreen(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                           const RED4ext::rtti::IType*)
{
    int32_t index = 0;
    RED4ext::Handle<RED4ext::IScriptable> target;
    float dist = 4.0f;
    float heightDelta = 0.0f;
    RED4ext::GetParameter(aFrame, &index);
    RED4ext::GetParameter(aFrame, &target);
    RED4ext::GetParameter(aFrame, &dist);
    RED4ext::GetParameter(aFrame, &heightDelta);
    aFrame->code++;
    auto* anchor = target ? reinterpret_cast<RED4ext::ent::Entity*>(target.GetPtr()) : nullptr;
    const std::string result = AttachScreenToAnchor(index, anchor, dist, heightDelta);
    LogToFile("attach", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_DetachScreen(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                           const RED4ext::rtti::IType*)
{
    int32_t index = 0;
    RED4ext::GetParameter(aFrame, &index);
    aFrame->code++;
    const std::string result = DetachScreenAttach(index);
    LogToFile("attach", result);
    if (aOut)
    {
        RED4ext::CString out(result.c_str());
        *aOut = out;
    }
}

void LiveView_ClearSlot(RED4ext::IScriptable*, RED4ext::CStackFrame* aFrame, RED4ext::CString* aOut,
                        const RED4ext::rtti::IType*)
{
    int32_t slot = 0;
    RED4ext::GetParameter(aFrame, &slot);
    aFrame->code++;
    ReturnLoggedString(aOut, "clear", [&] { return ClearSlot(slot); });
}

void LiveView_ClearAll(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                       const RED4ext::rtti::IType*)
{
    ReturnLoggedString(aOut, "clear", [] { return ClearAll(); });
}

void LiveView_ResetRuntime(RED4ext::IScriptable*, RED4ext::CStackFrame*, RED4ext::CString* aOut,
                           const RED4ext::rtti::IType*)
{
    ReturnLoggedString(aOut, "reset", [] { return ResetRuntime(); });
}

template <typename Fn>
void RegisterNative(RED4ext::CRTTISystem* rtti, const char* name, Fn fn, std::initializer_list<const char*> paramTypes,
                    const char* returnType = "String")
{
    const RED4ext::CBaseFunction::Flags flags = {.isNative = true, .isStatic = true};
    auto* function = RED4ext::CGlobalFunction::Create(name, name, fn);
    function->flags = flags;
    if (!function->SetReturnType(returnType))
    {
        LogToFile("error", std::string("REGISTER_BAD_RETURN ") + name + " " + returnType);
    }
    int32_t index = 0;
    for (const char* paramType : paramTypes)
    {
        const std::string paramName = "arg" + std::to_string(index++);
        if (!function->AddParam(paramType, paramName.c_str()))
        {
            LogToFile("error", std::string("REGISTER_BAD_PARAM ") + name + " " + paramType);
        }
    }
    rtti->RegisterFunction(function);
}

} // namespace

RED4EXT_C_EXPORT void RED4EXT_CALL RegisterTypes()
{
}

RED4EXT_C_EXPORT void RED4EXT_CALL PostRegisterTypes()
{
    auto* rtti = RED4ext::CRTTISystem::Get();
    if (!rtti)
    {
        LogToFile("error", "CRTTISystem unavailable while registering LiveView native functions");
        return;
    }

    RegisterNative(rtti, "LiveView_AttachPanel", &LiveView_AttachPanel,
                   {"Int32", "ref:GameObject", "Float", "Float", "Int32"});
    RegisterNative(rtti, "LiveView_DetachPanel", &LiveView_DetachPanel, {"Int32"});
    RegisterNative(rtti, "LiveView_AttachScreen", &LiveView_AttachScreen, {"Int32", "ref:GameObject", "Float", "Float"});
    RegisterNative(rtti, "LiveView_DetachScreen", &LiveView_DetachScreen, {"Int32"});
    RegisterNative(rtti, "LiveView_Version", &LiveView_Version, {});
    RegisterNative(rtti, "LiveView_SlotCount", &LiveView_SlotCount, {}, "Int32");
    RegisterNative(rtti, "LiveView_ScreenCount", &LiveView_ScreenCount, {}, "Int32");
    RegisterNative(rtti, "LiveView_SpawnEntity", &LiveView_SpawnEntity, {"String", "WorldTransform", "String"});
    RegisterNative(rtti, "LiveView_QueueSpawnProps", &LiveView_QueueSpawnProps, {"Int32", "Float", "Float", "Float"});
    RegisterNative(rtti, "LiveView_RespawnSlot", &LiveView_RespawnSlot, {"Int32", "String"});
    RegisterNative(rtti, "LiveView_SetProjectionPreset", &LiveView_SetProjectionPreset, {"Int32", "String"});
    RegisterNative(rtti, "LiveView_Ping", &LiveView_Ping, {});
    RegisterNative(rtti, "LiveView_Status", &LiveView_Status, {});
    RegisterNative(rtti, "LiveView_PanelInfo", &LiveView_PanelInfo, {"Int32"});
    RegisterNative(rtti, "LiveView_Activate", &LiveView_Activate, {"Int32", "Int32"});
    RegisterNative(rtti, "LiveView_SetPose", &LiveView_SetPose,
                   {"Int32", "Float", "Float", "Float", "Float", "Float", "Float", "Float"});
    RegisterNative(rtti, "LiveView_SetScreenPose", &LiveView_SetScreenPose,
                   {"Int32", "Float", "Float", "Float", "Float", "Float", "Float", "Float"});
    RegisterNative(rtti, "LiveView_ScreenInfo", &LiveView_ScreenInfo, {"Int32"});
    RegisterNative(rtti, "LiveView_SetSize", &LiveView_SetSize, {"Int32", "Float", "Float"});
    RegisterNative(rtti, "LiveView_SetFov", &LiveView_SetFov, {"Int32", "Float"});
    RegisterNative(rtti, "LiveView_SetProjection", &LiveView_SetProjection, {"Int32", "Float", "Float"});
    RegisterNative(rtti, "LiveView_SetAreaMultiplier", &LiveView_SetAreaMultiplier, {"Int32", "Float"});
    RegisterNative(rtti, "LiveView_SetDisplay", &LiveView_SetDisplay, {"Int32", "Int32"});
    RegisterNative(rtti, "LiveView_ClearSlot", &LiveView_ClearSlot, {"Int32"});
    RegisterNative(rtti, "LiveView_ClearAll", &LiveView_ClearAll, {});
    RegisterNative(rtti, "LiveView_ResetRuntime", &LiveView_ResetRuntime, {});
    LogInfo("bridge", "Registered LiveView native functions");
}

RED4EXT_C_EXPORT bool RED4EXT_CALL Main(RED4ext::v1::PluginHandle aHandle, RED4ext::v1::EMainReason aReason,
                                        const RED4ext::v1::Sdk* aSdk)
{
    switch (aReason)
    {
    case RED4ext::v1::EMainReason::Load:
    {
        g_handle = aHandle;
        g_sdk = aSdk;
        const auto pluginDir = GetPluginDirectory();
        if (!pluginDir.empty())
        {
            g_logPath = pluginDir / "LiveViewCore.log";
        }
        LogInfo("lifecycle", std::string("LiveViewCore v") + kPluginVersion + " loaded");
        InstallHooks(aSdk, aHandle);

        auto* rtti = RED4ext::CRTTISystem::Get();
        if (!rtti)
        {
            LogToFile("error", "CRTTISystem unavailable during LiveViewCore load");
            return false;
        }
        rtti->AddRegisterCallback(RegisterTypes);
        rtti->AddPostRegisterCallback(PostRegisterTypes);
        break;
    }
    case RED4ext::v1::EMainReason::Unload:
    {
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (auto& panel : g_panels)
            {
                if (panel.valid)
                {
                    DisablePanelLocked(panel);
                    panel = Panel{};
                }
            }
        }
        UninstallHooks(g_sdk, g_handle);
        LogToFile("lifecycle", "LiveViewCore unloaded");
        g_sdk = nullptr;
        g_handle = nullptr;
        break;
    }
    }
    return true;
}

RED4EXT_C_EXPORT void RED4EXT_CALL Query(RED4ext::v1::PluginInfo* aInfo)
{
    aInfo->name = L"LiveViewCore";
    aInfo->author = L"LiveView";
    aInfo->version = RED4EXT_V1_SEMVER(0, 3, 1);
    aInfo->runtime = RED4EXT_V1_RUNTIME_VERSION_LATEST;
    aInfo->sdk = RED4EXT_V1_SDK_VERSION_CURRENT;
}

RED4EXT_C_EXPORT uint32_t RED4EXT_CALL Supports()
{
    return RED4EXT_API_VERSION_1;
}
