#include "Il2CppHelper.hpp"
#include <Windows.h>

namespace Cache
{
    std::unordered_map<std::string, IL2CPP::Image*> assemblies;
    std::unordered_map<std::pair<std::string, std::string>, IL2CPP::Class*, PairHash> classes;
    std::unordered_map<std::tuple<std::string, std::string, std::string>, void*, TripleHash> namespacedClasses;
    std::unordered_map<std::string, void*> rawImages;

    using DomainGetFn = void* (*)();
    using AsmOpenFn = void* (*)(void*, const char*);
    using AsmImageFn = void* (*)(void*);
    using ClassFromNameFn = void* (*)(void*, const char*, const char*);

    static void* GetRawImage(const std::string& assembly)
    {
        if (auto it = rawImages.find(assembly); it != rawImages.end())
            return it->second;

        HMODULE m = GetModuleHandleA("GameAssembly.dll");
        auto get = [&](const char* name) -> void* { return m ? (void*)GetProcAddress(m, name) : nullptr; };

        auto domainGet = (DomainGetFn)get("il2cpp_domain_get");
        auto asmOpen = (AsmOpenFn)get("il2cpp_domain_assembly_open");
        auto asmImage = (AsmImageFn)get("il2cpp_assembly_get_image");
        if (!domainGet || !asmOpen || !asmImage) return nullptr;

        void* domain = domainGet();
        void* asmb = domain ? asmOpen(domain, assembly.c_str()) : nullptr;
        void* image = asmb ? asmImage(asmb) : nullptr;

        rawImages[assembly] = image;
        return image;
    }

    IL2CPP::Class* GetClass(const std::string& className, const std::string& assembly, const std::string& ns)
    {
        if (ns.empty())
        {
            // Original behaviour: global/no-namespace lookup through the existing Image wrapper.
            auto key = std::make_pair(assembly, className);

            if (auto it = classes.find(key); it != classes.end())
                return it->second;

            auto& assemblyPtr = assemblies.try_emplace(
                assembly,
                IL2CPP::Domain().OpenAssembly(assembly)
            ).first->second;

            auto klass = assemblyPtr->GetClass(className);
            classes[key] = klass;
            return klass;
        }

        // Namespace-aware path: resolve directly through il2cpp_class_from_name.
        auto nsKey = std::make_tuple(assembly, ns, className);
        if (auto it = namespacedClasses.find(nsKey); it != namespacedClasses.end())
            return reinterpret_cast<IL2CPP::Class*>(it->second);

        void* image = GetRawImage(assembly);
        if (!image)
        {
            namespacedClasses[nsKey] = nullptr;
            return nullptr;
        }

        HMODULE m = GetModuleHandleA("GameAssembly.dll");
        auto classFromName = m ? (ClassFromNameFn)GetProcAddress(m, "il2cpp_class_from_name") : nullptr;
        if (!classFromName)
        {
            namespacedClasses[nsKey] = nullptr;
            return nullptr;
        }

        void* raw = classFromName(image, ns.c_str(), className.c_str());
        namespacedClasses[nsKey] = raw;
        return reinterpret_cast<IL2CPP::Class*>(raw);
    }
}

LPVOID GetMappedPointer(std::string_view className, std::string_view methodName)
{
    auto klass = IL2CPP::ClassMapping::GetClass(className.data());
    if (!klass) throw std::runtime_error("Mapped class not found");

    auto method = klass->GetMethod(methodName.data());
    if (!method) throw std::runtime_error("Mapped class method not found");

    return method->GetPointer();
}

LPVOID GetMappedPointer(std::string_view className, uint64_t index)
{
    auto klass = IL2CPP::ClassMapping::GetClass(className.data());
    if (!klass) throw std::runtime_error("Mapped class not found");

    auto method = klass->GetMethod(index);
    if (!method) throw std::runtime_error("Mapped class method not found");

    return method->GetPointer();
}

LPVOID GetMappedPointer(std::string_view className, IL2CPP::SignaturePattern* pattern)
{
    auto klass = IL2CPP::ClassMapping::GetClass(className.data());
    if (!klass) throw std::runtime_error("Mapped class not found");

    auto method = klass->GetMethodByPattern(*pattern);
    if (!method) throw std::runtime_error("Mapped class method not found");

    return method->GetPointer();
}

void HookMethodOffset(uint64_t offset, LPVOID detour, LPVOID* original)
{
    static uint64_t moduleBase = reinterpret_cast<uint64_t>(GetModuleHandleA("GameAssembly.dll"));
    AttachHook(reinterpret_cast<LPVOID>(moduleBase + offset), detour, original);
}