#include "Core/FilePermissions.h"

#if JUCE_WINDOWS
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #include <windows.h>
    #include <aclapi.h>
#else
    #include <cerrno>
    #include <cstring>
    #include <sys/stat.h>
#endif

namespace eeq::core
{

bool restrictFileToOwner (const juce::File& file, juce::String* errorOut)
{
    if (! file.existsAsFile())
    {
        if (errorOut != nullptr)
            *errorOut = "File does not exist: " + file.getFullPathName();
        return false;
    }

#if JUCE_WINDOWS
    HANDLE tokenHandle = nullptr;
    if (! ::OpenProcessToken (::GetCurrentProcess(), TOKEN_QUERY, &tokenHandle))
    {
        if (errorOut != nullptr)
            *errorOut = "OpenProcessToken failed: " + juce::String ((int) ::GetLastError());
        return false;
    }

    DWORD tokenUserSize = 0;
    ::GetTokenInformation (tokenHandle, TokenUser, nullptr, 0, &tokenUserSize);
    if (tokenUserSize == 0)
    {
        const auto err = ::GetLastError();
        ::CloseHandle (tokenHandle);
        if (errorOut != nullptr)
            *errorOut = "GetTokenInformation size query failed: " + juce::String ((int) err);
        return false;
    }

    juce::HeapBlock<TOKEN_USER> tokenUser;
    tokenUser.malloc (1, tokenUserSize);
    if (! ::GetTokenInformation (tokenHandle, TokenUser, tokenUser.get(), tokenUserSize, &tokenUserSize))
    {
        const auto err = ::GetLastError();
        ::CloseHandle (tokenHandle);
        if (errorOut != nullptr)
            *errorOut = "GetTokenInformation failed: " + juce::String ((int) err);
        return false;
    }
    ::CloseHandle (tokenHandle);

    EXPLICIT_ACCESSW ea {};
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_WRITE;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = static_cast<LPWSTR> (tokenUser->User.Sid);

    PACL newDacl = nullptr;
    const DWORD aclRes = ::SetEntriesInAclW (1, &ea, nullptr, &newDacl);
    if (aclRes != ERROR_SUCCESS || newDacl == nullptr)
    {
        if (errorOut != nullptr)
            *errorOut = "SetEntriesInAclW failed: " + juce::String ((int) aclRes);
        return false;
    }

    const auto widePath = file.getFullPathName().toWideCharPointer();
    const DWORD secRes = ::SetNamedSecurityInfoW (
        const_cast<LPWSTR> (widePath),
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        nullptr,
        nullptr,
        newDacl,
        nullptr);

    ::LocalFree (newDacl);

    if (secRes != ERROR_SUCCESS)
    {
        if (errorOut != nullptr)
            *errorOut = "SetNamedSecurityInfoW failed: " + juce::String ((int) secRes);
        return false;
    }

    return true;
#else
    if (::chmod (file.getFullPathName().toRawUTF8(), 0600) != 0)
    {
        if (errorOut != nullptr)
            *errorOut = "chmod(0600) failed: " + juce::String (std::strerror (errno));
        return false;
    }
    return true;
#endif
}

} // namespace eeq::core
