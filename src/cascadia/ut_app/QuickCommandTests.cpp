// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "precomp.h"
#include "../TerminalApp/QuickCommands.h"

using namespace std::literals;
using namespace TerminalApp::QuickCommands;

namespace TerminalAppUnitTests
{
    class QuickCommandTests
    {
        BEGIN_TEST_CLASS(QuickCommandTests)
        END_TEST_CLASS()

        TEST_METHOD(SingleLineText)
        {
            VERIFY_IS_TRUE(IsValidInput(L"  echo 中文 🚀  "));
            VERIFY_IS_TRUE(IsValidInput(L"git log --oneline | head -n 2"));
            VERIFY_IS_TRUE(IsValidInput(std::wstring(4096, L'x')));
            VERIFY_IS_FALSE(IsValidInput(std::wstring(4097, L'x')));
            VERIFY_IS_FALSE(IsValidInput(L""));
            VERIFY_IS_FALSE(IsValidInput(L"   "));
        }

        TEST_METHOD(NoImplicitExecution)
        {
            VERIFY_IS_FALSE(IsValidInput(L"echo first\r\necho second"));
            VERIFY_IS_FALSE(IsValidInput(L"echo first\n"));
            VERIFY_IS_FALSE(IsValidInput(L"echo first\r"));
            VERIFY_IS_FALSE(IsValidInput(L"echo \x1b[201~"));
            VERIFY_IS_FALSE(IsValidInput(L"echo \0hidden"sv));
            VERIFY_IS_FALSE(IsValidInput(L"echo \u2028next"));
            VERIFY_IS_FALSE(IsValidInput(L"echo \u2029next"));
            VERIFY_IS_FALSE(IsValidInput(L"echo \u202Ehidden"));
            VERIFY_IS_FALSE(IsValidInput(L"echo \u2066hidden"));
            for (wchar_t ch = 0; ch <= 0x9f; ++ch)
            {
                if (ch < 0x20 || ch >= 0x7f)
                {
                    VERIFY_IS_FALSE(IsValidInput(std::wstring{ L'a', ch, L'b' }));
                }
            }
        }

        TEST_METHOD(UnicodeAndPreview)
        {
            VERIFY_IS_FALSE(IsValidInput(L"\u3000\u2002\u00a0"));
            VERIFY_IS_FALSE(IsValidInput(L"bad\xd800"));
            VERIFY_IS_FALSE(IsValidInput(L"\xdc00!"));
            VERIFY_IS_FALSE(IsValidInput(L"bad\xd800!"));
            VERIFY_IS_TRUE(Preview(L"  echo 中文 🚀  ") == L"  echo 中文 🚀  ");
            VERIFY_IS_TRUE(Preview(L"A\r\n\0B"sv) == L"A<U+000D><U+000A><U+0000>B");
            VERIFY_IS_TRUE(Preview(L"\x1b\u202E\xd800") == L"<U+001B><U+202E><U+D800>");
        }

        TEST_METHOD(InsertOnRelease)
        {
            using Key = winrt::Windows::System::VirtualKey;
            InsertKeys keys;
            for (const auto key : { Key::Enter, Key::Space })
            {
                keys.Press(key, false);
                keys.Press(key, true);
                VERIFY_IS_TRUE(keys.Held());
                VERIFY_IS_TRUE(keys.Release(key));
                VERIFY_IS_FALSE(keys.Release(key));
                VERIFY_IS_FALSE(keys.Held());

                keys.Press(key, false);
                keys.Cancel();
                keys.Press(key, true);
                VERIFY_IS_FALSE(keys.Release(key));
                keys.Press(key, true);
                VERIFY_IS_FALSE(keys.Release(key));
            }
            keys.Press(Key::Enter, false);
            keys.Press(Key::Space, false);
            VERIFY_IS_FALSE(keys.Release(Key::Space));
            VERIFY_IS_TRUE(keys.Held());
            VERIFY_IS_FALSE(keys.Release(Key::Enter));
            VERIFY_IS_FALSE(keys.Held());
        }
    };
}
