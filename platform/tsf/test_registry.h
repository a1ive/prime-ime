/* SPDX-License-Identifier: MPL-2.0 */
/* Keep the TSF hosts independent of the desktop user's method choices.
 * A parent process can supply a shared, temporary HKCU subtree. */
#ifndef PRIME_TEST_REGISTRY_H
#define PRIME_TEST_REGISTRY_H

class TestRegistry {
public:
    bool Init(const wchar_t *shared = nullptr)
    {
        if (shared) {
            if (RegOpenKeyExW(HKEY_CURRENT_USER, shared, 0, KEY_ALL_ACCESS, &key_) != ERROR_SUCCESS)
                return false;
        } else {
            GUID guid;
            wchar_t id[40];
            DWORD disposition;
            if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, 40))
                return false;
            swprintf_s(path_, L"Software\\PRIME-test-%s", id);
            if (RegCreateKeyExW(HKEY_CURRENT_USER, path_, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                                &key_, &disposition) != ERROR_SUCCESS ||
                disposition != REG_CREATED_NEW_KEY)
                return false;
            owned_ = true;
        }
        return RegOverridePredefKey(HKEY_CURRENT_USER, key_) == ERROR_SUCCESS;
    }
    ~TestRegistry()
    {
        if (key_) {
            RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
            RegCloseKey(key_);
        }
        if (owned_)
            RegDeleteTreeW(HKEY_CURRENT_USER, path_);
    }

private:
    HKEY key_ = nullptr;
    wchar_t path_[80] = {};
    bool owned_ = false;
};

#endif
