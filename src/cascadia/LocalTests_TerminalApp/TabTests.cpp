// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#include "pch.h"
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.UI.Xaml.Automation.Provider.h>

#include "../TerminalApp/ConnectionSidebar.h"
#include "../TerminalApp/TerminalPage.h"
#include "../TerminalApp/TerminalWindow.h"
#include "../TerminalApp/MinMaxCloseControl.h"
#include "../TerminalApp/TabRowControl.h"
#include "../TerminalApp/ShortcutActionDispatch.h"
#include "../TerminalApp/Tab.h"
#include "../TerminalApp/CommandPalette.h"
#include "../TerminalApp/ContentManager.h"
#include "CppWinrtTailored.h"
#include "../TerminalSettingsModel/ConnectionStore.h"
#include "../TerminalApp/ForwardListener.h"
#include "../TerminalApp/DebugTapConnection.h"

using namespace Microsoft::Console;
using namespace TerminalApp;
using namespace winrt::TerminalApp;
using namespace winrt::Microsoft::Terminal::Settings::Model;

using namespace WEX::Logging;
using namespace WEX::TestExecution;
using namespace WEX::Common;

using namespace winrt::Windows::ApplicationModel::DataTransfer;
using namespace winrt::Windows::Foundation::Collections;
using namespace winrt::Windows::System;
using namespace winrt::Windows::UI::Xaml;
using namespace winrt::Windows::UI::Xaml::Controls;
using namespace winrt::Windows::UI::Core;
using namespace winrt::Windows::UI::Text;

namespace winrt
{
    namespace MUX = Microsoft::UI::Xaml;
    namespace WUX = Windows::UI::Xaml;
    using IInspectable = Windows::Foundation::IInspectable;
}

namespace TerminalAppLocalTests
{
    // TODO:microsoft/terminal#3838:
    // Unfortunately, these tests _WILL NOT_ work in our CI. We're waiting for
    // an updated TAEF that will let us install framework packages when the test
    // package is deployed. Until then, these tests won't deploy in CI.

    class TabTests
    {
        // For this set of tests, we need to activate some XAML content. For
        // release builds, the application runs as a centennial application,
        // which lets us run full trust, and means that we need to use XAML
        // Islands to host our UI. However, in these tests, we don't really need
        // to run full trust - we just need to get some UI elements created. So
        // we can just rely on the normal UWP activation to create us.
        //
        // IMPORTANTLY! When tests need to make XAML objects, or do XAML things,
        // make sure to use RunOnUIThread. This helper will dispatch a lambda to
        // be run on the UI thread.

        BEGIN_TEST_CLASS(TabTests)
            TEST_CLASS_PROPERTY(L"RunAs", L"UAP")
            TEST_CLASS_PROPERTY(L"UAP:AppXManifest", L"TestHostAppXManifest.xml")
        END_TEST_CLASS()

        // These four tests act as canary tests. If one of them fails, then they
        // can help you identify if something much lower in the stack has
        // failed.
        TEST_METHOD(EnsureTestsActivate);
        TEST_METHOD(TryCreateConnectionType);
        TEST_METHOD(TryCreateXamlObjects);

        TEST_METHOD(TryInitializePage);
        TEST_METHOD(ConnectionSidebarSearchAndLaunch);
        TEST_METHOD(ConnectionSidebarSavedMetadata);
        TEST_METHOD(ConnectionSidebarGroupCollapse);
        TEST_METHOD(ConnectionSidebarEditor);
        TEST_METHOD(ConnectionSidebarSaveAndInherit);
        TEST_METHOD(ConnectionSidebarMenuAndKeyboard);
        TEST_METHOD(ConnectionSidebarToolSections);
        TEST_METHOD(ConnectionSidebarDiscoveredHostGroup);
        TEST_METHOD(QuickCommandIsolation);

        TEST_METHOD(CreateSimpleTerminalXamlType);
        TEST_METHOD(CreateTerminalMuxXamlType);
        TEST_METHOD(TabRowAppearance);
        TEST_METHOD(TabIconAfterProgress);

        TEST_METHOD(CreateTerminalPage);

        TEST_METHOD(DuplicateTabFromContextMenuUsesSourceTab);
        TEST_METHOD(TryDuplicateBadTab);
        TEST_METHOD(TryDuplicateBadPane);

        TEST_METHOD(TryZoomPane);
        TEST_METHOD(MoveFocusFromZoomedPane);
        TEST_METHOD(CloseZoomedPane);

        TEST_METHOD(SwapPanes);

        TEST_METHOD(NextMRUTab);
        TEST_METHOD(VerifyCommandPaletteTabSwitcherOrder);

        TEST_METHOD(TestWindowRenameSuccessful);
        TEST_METHOD(TestWindowRenameFailure);

        TEST_METHOD(TestPreviewCommitScheme);
        TEST_METHOD(TestPreviewDismissScheme);
        TEST_METHOD(TestPreviewSchemeWhilePreviewing);

        TEST_METHOD(TestClampSwitchToTab);

        TEST_METHOD(TestNewTabArgsOverrideProfileSettings);

        TEST_CLASS_SETUP(ClassSetup)
        {
            return true;
        }

        TEST_METHOD_CLEANUP(MethodCleanup)
        {
            return true;
        }

    private:
        void _initializeTerminalPage(winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage>& page,
                                     CascadiaSettings initialSettings);
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> _commonSetup();
        winrt::com_ptr<winrt::TerminalApp::implementation::WindowProperties> _windowProperties;
        winrt::com_ptr<winrt::TerminalApp::implementation::ContentManager> _contentManager;
    };

    template<typename TFunction>
    void TestOnUIThread(const TFunction& function)
    {
        const auto result = RunOnUIThread(function);
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::EnsureTestsActivate()
    {
        // This test was originally used to ensure that XAML Islands was
        // initialized correctly. Now, it's used to ensure that the tests
        // actually deployed and activated. This test _should_ always pass.
        VERIFY_IS_TRUE(true);
    }

    void TabTests::TryCreateConnectionType()
    {
        // Verify we can create a WinRT type we authored
        // Just creating it is enough to know that everything is working.
        winrt::Microsoft::Terminal::TerminalConnection::EchoConnection conn{};
        VERIFY_IS_NOT_NULL(conn);
    }

    void TabTests::TryCreateXamlObjects()
    {
        auto result = RunOnUIThread([]() {
            VERIFY_IS_TRUE(true, L"Congrats! We're running on the UI thread!");

            auto v = winrt::Windows::ApplicationModel::Core::CoreApplication::GetCurrentView();
            VERIFY_IS_NOT_NULL(v, L"Ensure we have a current view");
            // Verify we can create a some XAML objects
            // Just creating all of them is enough to know that everything is working.
            winrt::Windows::UI::Xaml::Controls::UserControl controlRoot;
            VERIFY_IS_NOT_NULL(controlRoot, L"Try making a UserControl");
            winrt::Windows::UI::Xaml::Controls::Grid root;
            VERIFY_IS_NOT_NULL(root, L"Try making a Grid");
            winrt::Windows::UI::Xaml::Controls::SwapChainPanel swapChainPanel;
            VERIFY_IS_NOT_NULL(swapChainPanel, L"Try making a SwapChainPanel");
            winrt::Windows::UI::Xaml::Controls::Primitives::ScrollBar scrollBar;
            VERIFY_IS_NOT_NULL(scrollBar, L"Try making a ScrollBar");
        });

        VERIFY_SUCCEEDED(result);
    }

    void TabTests::CreateSimpleTerminalXamlType()
    {
        winrt::com_ptr<winrt::TerminalApp::implementation::MinMaxCloseControl> mmcc{ nullptr };

        auto result = RunOnUIThread([&mmcc]() {
            mmcc = winrt::make_self<winrt::TerminalApp::implementation::MinMaxCloseControl>();
            VERIFY_IS_NOT_NULL(mmcc);
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::CreateTerminalMuxXamlType()
    {
        winrt::com_ptr<winrt::TerminalApp::implementation::TabRowControl> tabRowControl{ nullptr };

        auto result = RunOnUIThread([&tabRowControl]() {
            tabRowControl = winrt::make_self<winrt::TerminalApp::implementation::TabRowControl>();
            VERIFY_IS_NOT_NULL(tabRowControl);
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::TabRowAppearance()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        CascadiaSettings settings{ LR"({
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "showTabsInTitlebar": false,
            "theme": "Test",
            "themes": [{
                "name": "Test",
                "tabRow": { "background": "#151F30" },
                "tab": { "showCloseButton": "hover", "iconStyle": "monochrome" }
            }],
            "profiles": [
                { "name": "Local", "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}", "icon": "ms-appx:///taef.png", "closeOnExit": "never" },
                { "name": "Second", "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" }
            ]
        })", {} };
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page;
        _initializeTerminalPage(page, settings);
        TestOnUIThread([&]() {
            page->WindowActivated(true);
            page->_OpenNewTab(NewTerminalArgs{ 1 });
            VERIFY_IS_TRUE(page->_SelectTab(1));
            ActionEventArgs split{ SplitPaneArgs{ SplitType::Duplicate } };
            page->_HandleSplitPane(nullptr, split);
            page->UpdateLayout();
        });
        TestOnUIThread([&]() {
            using winrt::MUX::Controls::TabViewCloseButtonOverlayMode;
            using winrt::MUX::Controls::TabViewItem;
            const auto view = page->_tabView;
            VERIFY_ARE_EQUAL(2u, view.TabItems().Size());
            VERIFY_IS_TRUE(view.CloseButtonOverlayMode() == TabViewCloseButtonOverlayMode::OnPointerOver);
            const auto first = page->_tabs.GetAt(0).TabViewItem();
            const auto second = page->_tabs.GetAt(1).TabViewItem();
            VERIFY_IS_TRUE(first.IconSource().as<winrt::MUX::Controls::BitmapIconSource>().ShowAsMonochrome());
            VERIFY_IS_TRUE(second.IsSelected());
            VERIFY_ARE_EQUAL(2, page->_GetFocusedTabImpl()->GetLeafPaneCount());
            const auto surface = [](const TabViewItem& item) {
                return Media::VisualTreeHelper::GetChild(item, 0).as<FrameworkElement>().FindName(L"TabContainer").as<Grid>();
            };
            const auto inactive = surface(first);
            const auto active = surface(second);
            VERIFY_IS_TRUE((active.CornerRadius() == CornerRadius{ 6, 6, 6, 6 }));
            VERIFY_IS_TRUE(active.ActualHeight() > 0 && active.ActualHeight() < second.ActualHeight());
            VERIFY_IS_TRUE(inactive.Background().as<Media::SolidColorBrush>().Color().A == 0);
            const auto selectedColor = active.Background().as<Media::SolidColorBrush>().Color();
            VERIFY_IS_TRUE(selectedColor.A == 255);

            const auto secondTab = page->_GetTabImpl(page->_tabs.GetAt(1));
            const auto close = active.FindName(L"CloseButton").as<Button>();
            secondTab->CloseButtonVisibility(TabCloseButtonVisibility::Never);
            VERIFY_IS_TRUE(close.Visibility() == Visibility::Collapsed);
            secondTab->CloseButtonVisibility(TabCloseButtonVisibility::Always);
            VERIFY_IS_TRUE(close.Visibility() == Visibility::Visible);

            const auto custom = winrt::Windows::UI::Colors::Orange();
            page->_applyThemeColors(false);
            secondTab->SetRuntimeTabColor(custom);
            VERIFY_IS_TRUE(active.Background().as<Media::SolidColorBrush>().Color() == custom);
            page->_applyThemeColors(true);
            const auto systemBrush = Application::Current().Resources().Lookup(winrt::box_value(L"TabViewBackground"));
            VERIFY_IS_TRUE(page->TitlebarBrush() == systemBrush.as<Media::Brush>());
            VERIFY_IS_TRUE(active.Background().as<Media::SolidColorBrush>().Color() == selectedColor);
            page->_applyThemeColors(false);
            VERIFY_IS_TRUE((page->TitlebarBrush().as<Media::SolidColorBrush>().Color() == winrt::Windows::UI::Color{ 255, 21, 31, 48 }));
            VERIFY_IS_TRUE(active.Background().as<Media::SolidColorBrush>().Color() == custom);

            VERIFY_IS_TRUE(VisualStateManager::GoToState(first, L"PointerOver", false));
            VERIFY_IS_TRUE(inactive.Background().as<Media::SolidColorBrush>().Color().A > 0);
            VERIFY_IS_TRUE(VisualStateManager::GoToState(first, L"Normal", false));
            VERIFY_IS_TRUE(page->_SelectTab(0));
            VERIFY_ARE_EQUAL(1, page->_GetFocusedTabImpl()->GetLeafPaneCount());
            // Selecting a different tab reapplies the system's contrast setting.
            page->_applyThemeColors(false);
            VERIFY_IS_TRUE(active.Background().Opacity() < 1.0);
            secondTab->ResetRuntimeTabColor();
            VERIFY_IS_TRUE(active.Background().as<Media::SolidColorBrush>().Color().A == 0);
        });
    }

    void TabTests::TabIconAfterProgress()
    {
        auto page = _commonSetup();
        TestOnUIThread([&]() {
            const auto tab = page->_GetFocusedTabImpl();
            const auto item = tab->TabViewItem();
            const winrt::hstring icon{ L"ms-appx:///taef.png" };
            tab->UpdateIcon(icon, IconStyle::Default);
            VERIFY_IS_NOT_NULL(item.IconSource());
            tab->HideIcon(true);
            VERIFY_IS_NULL(item.IconSource());
            tab->UpdateIcon(icon, IconStyle::Hidden);
            tab->HideIcon(false);
            VERIFY_IS_NULL(item.IconSource());
            VERIFY_IS_TRUE(tab->Icon().empty());
            tab->UpdateIcon(icon, IconStyle::Monochrome);
            tab->HideIcon(true);
            tab->HideIcon(false);
            VERIFY_IS_TRUE(item.IconSource().as<winrt::MUX::Controls::BitmapIconSource>().ShowAsMonochrome());
        });
    }

    void TabTests::CreateTerminalPage()
    {
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page{ nullptr };

        _windowProperties = winrt::make_self<winrt::TerminalApp::implementation::WindowProperties>();
        winrt::TerminalApp::WindowProperties props = *_windowProperties;

        _contentManager = winrt::make_self<winrt::TerminalApp::implementation::ContentManager>();
        winrt::TerminalApp::ContentManager contentManager = *_contentManager;

        auto result = RunOnUIThread([&page, props, contentManager]() {
            page = winrt::make_self<winrt::TerminalApp::implementation::TerminalPage>(props, contentManager);
            VERIFY_IS_NOT_NULL(page);
        });
        VERIFY_SUCCEEDED(result);
    }

    // Method Description:
    // - This is a helper to set up a TerminalPage for a unittest. This method
    //   does a couple things:
    //   * Create()'s a TerminalPage with the given settings. Constructing a
    //     TerminalPage so that we can get at its implementation is wacky, so
    //     this helper will do it correctly for you, even if this doesn't make a
    //     ton of sense on the surface. This is also why you need to pass both a
    //     projection and a com_ptr to this method.
    //   * It will use the provided settings object to initialize the TerminalPage
    //   * It will add the TerminalPage to the test Application, so that we can
    //     get actual layout events. Much of the Terminal assumes there's a
    //     non-zero ActualSize to the Terminal window, and adding the Page to
    //     the Application will make it behave as expected.
    //   * It will wait for the TerminalPage to finish initialization before
    //     returning control to the caller. It does this by creating an event and
    //     only setting the event when the TerminalPage raises its Initialized
    //     event, to signal that startup is complete. At this point, there will
    //     be one tab with the default profile in the page.
    //   * It will also ensure that the first tab is focused, since that happens
    //     asynchronously in the application typically.
    // Arguments:
    // - page: a TerminalPage implementation ptr that will receive the new TerminalPage instance
    // - initialSettings: a CascadiaSettings to initialize the TerminalPage with.
    // Return Value:
    // - <none>
    void TabTests::_initializeTerminalPage(winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage>& page,
                                           CascadiaSettings initialSettings)
    {
        // This is super wacky, but we can't just initialize the
        // com_ptr<impl::TerminalPage> in the lambda and assign it back out of
        // the lambda. We'll crash trying to get a weak_ref to the TerminalPage
        // during TerminalPage::Create() below.
        //
        // Instead, create the winrt object, then get a com_ptr to the
        // implementation _from_ the winrt object. This seems to work, even if
        // it's weird.
        winrt::TerminalApp::TerminalPage projectedPage{ nullptr };

        _windowProperties = winrt::make_self<winrt::TerminalApp::implementation::WindowProperties>();
        winrt::TerminalApp::WindowProperties props = *_windowProperties;
        _contentManager = winrt::make_self<winrt::TerminalApp::implementation::ContentManager>();
        winrt::TerminalApp::ContentManager contentManager = *_contentManager;
        Log::Comment(NoThrowString().Format(L"Construct the TerminalPage"));
        auto result = RunOnUIThread([&projectedPage, &page, initialSettings, props, contentManager]() {
            projectedPage = winrt::TerminalApp::TerminalPage(props, contentManager);
            page.copy_from(winrt::get_self<winrt::TerminalApp::implementation::TerminalPage>(projectedPage));
            page->SetSettings(initialSettings, false);
        });
        VERIFY_SUCCEEDED(result);

        VERIFY_IS_NOT_NULL(page);
        VERIFY_IS_NOT_NULL(page->_settings);

        ::details::Event waitForInitEvent;
        if (!waitForInitEvent.IsValid())
        {
            VERIFY_SUCCEEDED(HRESULT_FROM_WIN32(::GetLastError()));
        }
        page->Initialized([&waitForInitEvent](auto&&, auto&&) {
            waitForInitEvent.Set();
        });

        Log::Comment(L"Create() the TerminalPage");

        result = RunOnUIThread([&page]() {
            VERIFY_IS_NOT_NULL(page);
            VERIFY_IS_NOT_NULL(page->_settings);
            page->Create();
            Log::Comment(L"Create()'d the page successfully");

            // Build a NewTab action, to make sure we start with one. The real
            // Terminal will always get one from AppCommandlineArgs.
            NewTerminalArgs newTerminalArgs{};
            NewTabArgs args{ newTerminalArgs };
            ActionAndArgs newTabAction{ ShortcutAction::NewTab, args };
            // push the arg onto the front
            page->_startupActions.push_back(std::move(newTabAction));
            Log::Comment(L"Added a single newTab action");

            auto app = ::winrt::Windows::UI::Xaml::Application::Current();

            winrt::TerminalApp::TerminalPage pp = *page;
            winrt::Windows::UI::Xaml::Window::Current().Content(pp);
            winrt::Windows::UI::Xaml::Window::Current().Activate();
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Wait for the page to finish initializing...");
        VERIFY_SUCCEEDED(waitForInitEvent.Wait());
        Log::Comment(L"...Done");

        result = RunOnUIThread([&page]() {
            // In the real app, this isn't a problem, but doesn't happen
            // reliably in the unit tests.
            Log::Comment(L"Ensure we set the first tab as the selected one.");
            auto tab = page->_tabs.GetAt(0);
            auto tabImpl = page->_GetTabImpl(tab);
            page->_tabView.SelectedItem(tabImpl->TabViewItem());
            page->_UpdatedSelectedTab(tab);
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::TryInitializePage()
    {
        // This is a very simple test to prove we can create settings and a
        // TerminalPage and not only create them successfully, but also create a
        // tab using those settings successfully.

        // - - - IMPORTANT - - -
        // GH#14623: "closeOnExit": "never" is important for all test profiles. Without
        // it, the spawned process exits immediately in the UAP test environment,
        // and the default "automatic" close-on-exit behavior removes the
        // tab/pane asynchronously, racing against test assertions.
        static constexpr std::wstring_view settingsJson0{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                {
                    "name" : "profile0",
                    "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
                    "historySize": 1,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "historySize": 2,
                    "closeOnExit": "never"
                }
            ]
        })" };

        CascadiaSettings settings0{ settingsJson0, {} };
        VERIFY_IS_NOT_NULL(settings0);

        // This is super wacky, but we can't just initialize the
        // com_ptr<impl::TerminalPage> in the lambda and assign it back out of
        // the lambda. We'll crash trying to get a weak_ref to the TerminalPage
        // during TerminalPage::Create() below.
        //
        // Instead, create the winrt object, then get a com_ptr to the
        // implementation _from_ the winrt object. This seems to work, even if
        // it's weird.
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page{ nullptr };
        _initializeTerminalPage(page, settings0);

        auto result = RunOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::DuplicateTabFromContextMenuUsesSourceTab()
    {
        auto page = _commonSetup();
        TestOnUIThread([&page]() {
            page->_OpenNewTab(NewTerminalArgs{ 1 });
            VERIFY_ARE_EQUAL(2u, page->_tabs.Size());
            VERIFY_IS_TRUE(page->_SelectTab(1));

            const auto sourceTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            const auto focusedTab = page->_GetFocusedTab();
            VERIFY_IS_NOT_NULL(focusedTab);
            const auto sourceProfile = sourceTab->GetFocusedProfile().Guid();
            const auto focusedProfile = page->_GetTabImpl(focusedTab)->GetFocusedProfile().Guid();
            VERIFY_IS_TRUE(sourceProfile != focusedProfile);

            const auto countTabsWithProfile = [&](const winrt::guid& profile) {
                uint32_t count = 0;
                for (const auto& tab : page->_tabs)
                {
                    if (page->_GetTabImpl(tab)->GetFocusedProfile().Guid() == profile)
                    {
                        ++count;
                    }
                }
                return count;
            };

            sourceTab->_duplicateTabClicked(nullptr, nullptr);
            VERIFY_ARE_EQUAL(3u, page->_tabs.Size());
            VERIFY_ARE_EQUAL(2u, countTabsWithProfile(sourceProfile));

            uint32_t focusedTabIndex{};
            VERIFY_IS_TRUE(page->_tabs.IndexOf(focusedTab, focusedTabIndex));
            VERIFY_IS_TRUE(page->_SelectTab(focusedTabIndex));
            VERIFY_IS_TRUE(page->_actionDispatch->DoAction(ActionAndArgs{ ShortcutAction::DuplicateTab, nullptr }));
            VERIFY_ARE_EQUAL(4u, page->_tabs.Size());
            VERIFY_ARE_EQUAL(2u, countTabsWithProfile(focusedProfile));
        });
    }

    void TabTests::TryDuplicateBadTab()
    {
        // * Create a tab with a profile with GUID 1
        // * Reload the settings so that GUID 1 is no longer in the list of profiles
        // * Dispatch DuplicateTab for the focused tab
        // * A new tab should be created without crashing
        //
        // Created to test GH#2455

        static constexpr std::wstring_view settingsJson0{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                {
                    "name" : "profile0",
                    "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
                    "historySize": 1,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "historySize": 2,
                    "closeOnExit": "never"
                }
            ]
        })" };

        static constexpr std::wstring_view settingsJson1{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "historySize": 2,
                    "closeOnExit": "never"
                }
            ]
        })" };

        CascadiaSettings settings0{ settingsJson0, {} };
        VERIFY_IS_NOT_NULL(settings0);

        CascadiaSettings settings1{ settingsJson1, {} };
        VERIFY_IS_NOT_NULL(settings1);

        const auto guid1 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-1111-49a3-80bd-e8fdd045185c}");
        const auto guid2 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-2222-49a3-80bd-e8fdd045185c}");
        const auto guid3 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-3333-49a3-80bd-e8fdd045185c}");

        // This is super wacky, but we can't just initialize the
        // com_ptr<impl::TerminalPage> in the lambda and assign it back out of
        // the lambda. We'll crash trying to get a weak_ref to the TerminalPage
        // during TerminalPage::Create() below.
        //
        // Instead, create the winrt object, then get a com_ptr to the
        // implementation _from_ the winrt object. This seems to work, even if
        // it's weird.
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page{ nullptr };
        _initializeTerminalPage(page, settings0);

        auto result = RunOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Duplicate the first tab");
        result = RunOnUIThread([&page]() {
            VERIFY_IS_TRUE(page->_actionDispatch->DoAction(ActionAndArgs{ ShortcutAction::DuplicateTab, nullptr }));
            VERIFY_ARE_EQUAL(2u, page->_tabs.Size());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(NoThrowString().Format(
            L"Change the settings of the TerminalPage so the first profile is "
            L"no longer in the list of profiles"));
        result = RunOnUIThread([&page, settings1]() {
            page->_settings = settings1;
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Duplicate the tab, and don't crash");
        result = RunOnUIThread([&page]() {
            VERIFY_IS_TRUE(page->_actionDispatch->DoAction(ActionAndArgs{ ShortcutAction::DuplicateTab, nullptr }));
            VERIFY_ARE_EQUAL(3u, page->_tabs.Size(), L"We should successfully duplicate a tab hosting a deleted profile.");
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::TryDuplicateBadPane()
    {
        // * Create a tab with a profile with GUID 1
        // * Reload the settings so that GUID 1 is no longer in the list of profiles
        // * Try calling _SplitPane(Duplicate) on tab 1
        // * No new pane should be created (and more importantly, the app should not crash)
        //
        // Created to test GH#2455

        static constexpr std::wstring_view settingsJson0{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                {
                    "name" : "profile0",
                    "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
                    "historySize": 1,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "historySize": 2,
                    "closeOnExit": "never"
                }
            ]
        })" };

        static constexpr std::wstring_view settingsJson1{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "historySize": 2,
                    "closeOnExit": "never"
                }
            ]
        })" };

        CascadiaSettings settings0{ settingsJson0, {} };
        VERIFY_IS_NOT_NULL(settings0);

        CascadiaSettings settings1{ settingsJson1, {} };
        VERIFY_IS_NOT_NULL(settings1);

        const auto guid1 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-1111-49a3-80bd-e8fdd045185c}");
        const auto guid2 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-2222-49a3-80bd-e8fdd045185c}");
        const auto guid3 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-3333-49a3-80bd-e8fdd045185c}");

        // This is super wacky, but we can't just initialize the
        // com_ptr<impl::TerminalPage> in the lambda and assign it back out of
        // the lambda. We'll crash trying to get a weak_ref to the TerminalPage
        // during TerminalPage::Create() below.
        //
        // Instead, create the winrt object, then get a com_ptr to the
        // implementation _from_ the winrt object. This seems to work, even if
        // it's weird.
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page{ nullptr };
        _initializeTerminalPage(page, settings0);

        auto result = RunOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
        VERIFY_SUCCEEDED(result);

        result = RunOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(1, tab->GetLeafPaneCount());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(NoThrowString().Format(L"Duplicate the first pane"));
        result = RunOnUIThread([&page]() {
            page->_SplitPane(nullptr, SplitDirection::Automatic, 0.5f, page->_MakePane(nullptr, page->_GetFocusedTab(), nullptr));

            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, tab->GetLeafPaneCount());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(NoThrowString().Format(
            L"Change the settings of the TerminalPage so the first profile is "
            L"no longer in the list of profiles"));
        result = RunOnUIThread([&page, settings1]() {
            page->_settings = settings1;
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(NoThrowString().Format(L"Duplicate the pane, and don't crash"));
        result = RunOnUIThread([&page]() {
            page->_SplitPane(nullptr, SplitDirection::Automatic, 0.5f, page->_MakePane(nullptr, page->_GetFocusedTab(), nullptr));

            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(3,
                             tab->GetLeafPaneCount(),
                             L"We should successfully duplicate a pane hosting a deleted profile.");
        });
        VERIFY_SUCCEEDED(result);

        auto cleanup = wil::scope_exit([] {
            auto result = RunOnUIThread([]() {
                // There's something causing us to crash north of
                // TSFInputControl::NotifyEnter, or LayoutRequested. It's very
                // unclear what that issue is. Since these tests don't run in
                // CI, simply log a message so that the dev running these tests
                // knows it's expected.
                Log::Comment(L"This test often crashes on cleanup, even when it succeeds. If it succeeded, then crashes, that's okay.");
            });
            VERIFY_SUCCEEDED(result);
        });
    }

    // Method Description:
    // - This is a helper method for setting up a TerminalPage with some common
    //   settings, and creating the first tab.
    // Arguments:
    // - <none>
    // Return Value:
    // - The initialized TerminalPage, ready to use.
    winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> TabTests::_commonSetup()
    {
        static constexpr std::wstring_view settingsJson0{ LR"(
        {
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "showTabsInTitlebar": false,
            "profiles": [
                {
                    "name" : "profile0",
                    "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
                    "tabTitle" : "Profile 0",
                    "historySize": 1,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile1",
                    "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}",
                    "tabTitle" : "Profile 1",
                    "historySize": 2,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile2",
                    "guid": "{6239a42c-3333-49a3-80bd-e8fdd045185c}",
                    "tabTitle" : "Profile 2",
                    "historySize": 3,
                    "closeOnExit": "never"
                },
                {
                    "name" : "profile3",
                    "guid": "{6239a42c-4444-49a3-80bd-e8fdd045185c}",
                    "tabTitle" : "Profile 3",
                    "historySize": 4,
                    "closeOnExit": "never"
                }
            ],
            "schemes":
            [
                {
                    "name": "Campbell",
                    "foreground": "#CCCCCC",
                    "background": "#0C0C0C",
                    "cursorColor": "#FFFFFF",
                    "black": "#0C0C0C",
                    "red": "#C50F1F",
                    "green": "#13A10E",
                    "yellow": "#C19C00",
                    "blue": "#0037DA",
                    "purple": "#881798",
                    "cyan": "#3A96DD",
                    "white": "#CCCCCC",
                    "brightBlack": "#767676",
                    "brightRed": "#E74856",
                    "brightGreen": "#16C60C",
                    "brightYellow": "#F9F1A5",
                    "brightBlue": "#3B78FF",
                    "brightPurple": "#B4009E",
                    "brightCyan": "#61D6D6",
                    "brightWhite": "#F2F2F2"
                },
                {
                    "name": "Vintage",
                    "foreground": "#C0C0C0",
                    "background": "#000000",
                    "cursorColor": "#FFFFFF",
                    "black": "#000000",
                    "red": "#800000",
                    "green": "#008000",
                    "yellow": "#808000",
                    "blue": "#000080",
                    "purple": "#800080",
                    "cyan": "#008080",
                    "white": "#C0C0C0",
                    "brightBlack": "#808080",
                    "brightRed": "#FF0000",
                    "brightGreen": "#00FF00",
                    "brightYellow": "#FFFF00",
                    "brightBlue": "#0000FF",
                    "brightPurple": "#FF00FF",
                    "brightCyan": "#00FFFF",
                    "brightWhite": "#FFFFFF"
                },
                {
                    "name": "One Half Light",
                    "foreground": "#383A42",
                    "background": "#FAFAFA",
                    "cursorColor": "#4F525D",
                    "black": "#383A42",
                    "red": "#E45649",
                    "green": "#50A14F",
                    "yellow": "#C18301",
                    "blue": "#0184BC",
                    "purple": "#A626A4",
                    "cyan": "#0997B3",
                    "white": "#FAFAFA",
                    "brightBlack": "#4F525D",
                    "brightRed": "#DF6C75",
                    "brightGreen": "#98C379",
                    "brightYellow": "#E4C07A",
                    "brightBlue": "#61AFEF",
                    "brightPurple": "#C577DD",
                    "brightCyan": "#56B5C1",
                    "brightWhite": "#FFFFFF"
                }
            ]
        })" };

        CascadiaSettings settings0{ settingsJson0, {} };
        VERIFY_IS_NOT_NULL(settings0);

        const auto guid1 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-1111-49a3-80bd-e8fdd045185c}");
        const auto guid2 = Microsoft::Console::Utils::GuidFromString(L"{6239a42c-2222-49a3-80bd-e8fdd045185c}");

        // This is super wacky, but we can't just initialize the
        // com_ptr<impl::TerminalPage> in the lambda and assign it back out of
        // the lambda. We'll crash trying to get a weak_ref to the TerminalPage
        // during TerminalPage::Create() below.
        //
        // Instead, create the winrt object, then get a com_ptr to the
        // implementation _from_ the winrt object. This seems to work, even if
        // it's weird.
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page{ nullptr };
        _initializeTerminalPage(page, settings0);

        auto result = RunOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
        VERIFY_SUCCEEDED(result);

        return page;
    }

    // The UAP test host has its own settings directory. Keep the cases
    // independent even when the same package was used for an earlier run.
    static auto testConnectionData(const std::string_view json)
    {
        const auto path = TerminalConnections::path(CascadiaSettings::SettingsDirectory());
        const auto existed = std::filesystem::exists(path);
        const auto original = til::io::read_file_as_utf8_string_if_exists(path);
        til::io::write_utf8_string_to_file_atomic(path, json);
        return wil::scope_exit([path, original, existed]() noexcept {
            try
            {
                if (!existed)
                {
                    std::filesystem::remove(path);
                }
                else
                {
                    til::io::write_utf8_string_to_file_atomic(path, original);
                }
            }
            CATCH_LOG();
        });
    }

    // Exercise the actual event wiring. Button invocations queue work on the UI thread.
    static void invokeSidebarButton(const winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage>& page, const wchar_t* name)
    {
        TestOnUIThread([&]() {
            const auto button = page->Connections().FindName(name).as<Button>();
            Automation::Peers::ButtonAutomationPeer peer{ button };
            peer.GetPattern(Automation::Peers::PatternInterface::Invoke).as<Automation::Provider::IInvokeProvider>().Invoke();
        });
    }

    void TabTests::ConnectionSidebarSearchAndLaunch()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData("{}");
        auto page = _commonSetup();
        TestOnUIThread([&]() {
            VERIFY_IS_NOT_NULL(page->Connections());
            page->Connections().FindName(L"ConnectionSearch").as<TextBox>().Text(L"pF2");
        });
        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_ARE_EQUAL(1u, list.Items().Size());
            VERIFY_ARE_EQUAL(0, list.SelectedIndex());
            const auto item = list.SelectedItem().as<ConnectionItem>();
            VERIFY_IS_NOT_NULL(item);
            VERIFY_IS_TRUE(item.Label() == L"profile2");
            VERIFY_IS_FALSE(item.IsSsh());
            VERIFY_IS_FALSE(item.IsFavorite());
            VERIFY_IS_FALSE(item.Detail().empty());
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionCount").as<TextBlock>().Text() == L"1 个连接");
        });
        invokeSidebarButton(page, L"ConnectionLaunch");
        invokeSidebarButton(page, L"ConnectionLaunch");
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(3u, page->_tabs.Size());
            const auto first = page->_GetTabImpl(page->_tabs.GetAt(1));
            const auto second = page->_GetTabImpl(page->_tabs.GetAt(2));
            VERIFY_IS_TRUE(first->GetFocusedProfile().Name() == L"profile2");
            VERIFY_IS_TRUE(second->GetFocusedProfile().Name() == L"profile2");
            VERIFY_IS_FALSE(first->GetActiveTerminalControl() == second->GetActiveTerminalControl());
            const auto recent = TerminalConnections::load(CascadiaSettings::SettingsDirectory()).GetNamedObject(L"recent");
            VERIFY_IS_TRUE(recent.GetNamedNumber(winrt::to_hstring(second->GetFocusedProfile().Guid())) > 0);
            page->Connections().FindName(L"ConnectionSearch").as<TextBox>().Text(L"unmatched");
            // A quick Enter must never launch the previous match.
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionList").as<ListView>().SelectedIndex() == -1);
        });
        invokeSidebarButton(page, L"ConnectionLaunch");
        invokeSidebarButton(page, L"ConnectionsToggle");
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(0u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
            VERIFY_ARE_EQUAL(3u, page->_tabs.Size());
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionsBody").as<Grid>().Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(page->TabContent().ActualWidth() > 0);
        });
        invokeSidebarButton(page, L"ConnectionsToggle");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionsBody").as<Grid>().Visibility() == Visibility::Visible);
        });
    }

    void TabTests::ConnectionSidebarSavedMetadata()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        constexpr auto id = L"{6239a42c-3333-49a3-80bd-e8fdd045185c}";
        const auto restore = testConnectionData(R"({
            "items": {
                "{6239a42c-3333-49a3-80bd-e8fdd045185c}": { "name": "profile2", "group": "QA", "ssh": "stage-box" }
            },
            "favorites": { "{6239a42c-3333-49a3-80bd-e8fdd045185c}": true },
            "recent": {
                "{6239a42c-1111-49a3-80bd-e8fdd045185c}": 11,
                "{6239a42c-3333-49a3-80bd-e8fdd045185c}": 42
            }
        })");
        auto page = _commonSetup();
        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            const auto item = list.SelectedItem().as<ConnectionItem>();
            VERIFY_IS_NOT_NULL(item);
            VERIFY_IS_TRUE(item.IsFavorite());
            VERIFY_IS_TRUE(item.IsSsh());
            VERIFY_IS_TRUE(item.Id() == id);
            VERIFY_IS_TRUE(item.Label() == L"profile2");
            VERIFY_IS_TRUE(item.Detail() == L"QA · SSH · stage-box");
            const auto group = page->Connections().FindName(L"ConnectionGroupFilter").as<ComboBox>();
            VERIFY_ARE_EQUAL(2u, group.Items().Size());
            group.SelectedIndex(1);
            VERIFY_ARE_EQUAL(1u, list.Items().Size());
            group.SelectedIndex(0);
            VERIFY_IS_NOT_NULL(list.SelectedItem());
            VERIFY_IS_TRUE(list.SelectedItem().as<ConnectionItem>().Id() == id);
        });
        invokeSidebarButton(page, L"ConnectionStar");
        TestOnUIThread([&]() {
            // Removing the star moves this entry to a different row.
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_IS_TRUE(list.SelectedIndex() > 0);
            const auto item = list.SelectedItem().as<ConnectionItem>();
            VERIFY_IS_NOT_NULL(item);
            VERIFY_IS_TRUE(item.Id() == id);
            VERIFY_IS_FALSE(item.IsFavorite());
        });
        invokeSidebarButton(page, L"ConnectionRecent");
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(2u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionList").as<ListView>().SelectedIndex() == 0);
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_FALSE(data.GetNamedObject(L"favorites").GetNamedBoolean(id, false));
            VERIFY_IS_TRUE(data.GetNamedObject(L"items").HasKey(id));
        });
        invokeSidebarButton(page, L"ConnectionRecent");
        TestOnUIThread([&]() {
            const auto search = page->Connections().FindName(L"ConnectionSearch").as<TextBox>();
            search.Text(L"未分组");
            VERIFY_ARE_EQUAL(3u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
            search.Text(L"StGbx");
        });
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(1u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionList").as<ListView>().SelectedIndex() == 0);
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
        invokeSidebarButton(page, L"ConnectionStar");
        invokeSidebarButton(page, L"ConnectionRemove");
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_TRUE(data.GetNamedObject(L"items").HasKey(id));
            VERIFY_IS_TRUE(data.GetNamedObject(L"favorites").GetNamedBoolean(id, false));
        });
        invokeSidebarButton(page, L"ConnectionRemove");
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_FALSE(data.GetNamedObject(L"items").HasKey(id));
            VERIFY_IS_FALSE(data.GetNamedObject(L"favorites").HasKey(id));
            VERIFY_IS_FALSE(data.GetNamedObject(L"recent").HasKey(id));
            VERIFY_ARE_EQUAL(0u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
        });
    }

    void TabTests::ConnectionSidebarGroupCollapse()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData(R"({
            "items": {
                "{6239a42c-1111-49a3-80bd-e8fdd045185c}": { "name": "profile0", "group": "QA" },
                "{6239a42c-2222-49a3-80bd-e8fdd045185c}": { "name": "profile1", "group": "Dev" },
                "{6239a42c-3333-49a3-80bd-e8fdd045185c}": { "name": "profile2", "group": "QA", "ssh": "stage-box" },
                "{6239a42c-4444-49a3-80bd-e8fdd045185c}": { "name": "profile3", "group": "Dev" }
            }
        })");
        const auto page = _commonSetup();
        const auto toggle = [&](const wchar_t* group) {
            TestOnUIThread([&]() {
                const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
                list.UpdateLayout();
                // The header must remain reachable even when every group is empty.
                for (const auto& child : list.ItemsPanelRoot().Children())
                {
                    if (const auto header = child.try_as<ListViewHeaderItem>())
                    {
                        const auto button = header.ContentTemplateRoot().as<Button>();
                        if (std::wstring_view{ Automation::AutomationProperties::GetName(button) }.find(group) != std::wstring_view::npos)
                        {
                            Automation::Peers::ButtonAutomationPeer peer{ button };
                            peer.GetPattern(Automation::Peers::PatternInterface::Invoke).as<Automation::Provider::IInvokeProvider>().Invoke();
                            return;
                        }
                    }
                }
                VERIFY_FAIL(L"Missing group header button");
            });
        };

        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_ARE_EQUAL(4u, list.Items().Size());
            for (const auto& item : list.Items())
            {
                VERIFY_IS_NOT_NULL(item.try_as<ConnectionItem>());
            }
            VERIFY_IS_TRUE(list.Items().GetAt(1).as<ConnectionItem>().Label() == L"profile2");
            list.SelectedItem(list.Items().GetAt(3));
        });
        toggle(L"QA");
        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_ARE_EQUAL(2u, list.Items().Size());
            VERIFY_IS_TRUE(list.SelectedItem().as<ConnectionItem>().Label() == L"profile3");
            const auto search = page->Connections().FindName(L"ConnectionSearch").as<TextBox>();
            search.Text(L"stage-box");
            VERIFY_ARE_EQUAL(1u, list.Items().Size());
            VERIFY_IS_TRUE(list.SelectedItem().as<ConnectionItem>().Label() == L"profile2");
            search.Text(L"QA");
            VERIFY_ARE_EQUAL(2u, list.Items().Size());
            search.Text(L"");
            VERIFY_ARE_EQUAL(2u, list.Items().Size());
            VERIFY_IS_TRUE(list.Items().GetAt(0).as<ConnectionItem>().Label() == L"profile1");
        });
        toggle(L"Dev");
        invokeSidebarButton(page, L"ConnectionLaunch");
        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_ARE_EQUAL(0u, list.Items().Size());
            VERIFY_IS_NULL(list.SelectedItem());
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
            const auto search = page->Connections().FindName(L"ConnectionSearch").as<TextBox>();
            search.Text(L"profile");
            VERIFY_ARE_EQUAL(4u, list.Items().Size());
            search.Text(L"");
            VERIFY_ARE_EQUAL(0u, list.Items().Size());
        });
        toggle(L"QA");
        invokeSidebarButton(page, L"ConnectionsToggle");
        invokeSidebarButton(page, L"ConnectionsToggle");
        TestOnUIThread([&]() {
            const auto list = page->Connections().FindName(L"ConnectionList").as<ListView>();
            VERIFY_ARE_EQUAL(2u, list.Items().Size());
            VERIFY_IS_TRUE(list.SelectedItem().as<ConnectionItem>().Label() == L"profile0");
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
    }

    void TabTests::ConnectionSidebarEditor()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData(R"({
            "groups": { "QA": { "directory": "C:\\QA", "env": "MODE=dev" } },
            "items": {
                "{6239a42c-1111-49a3-80bd-e8fdd045185c}": {
                    "name": "profile0", "group": "QA", "directory": "C:\\Override", "env": "MODE=test"
                }
            }
        })");
        auto page = _commonSetup();
        invokeSidebarButton(page, L"ConnectionEdit");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"EntryGroup").as<TextBox>().Text() == L"QA");
            VERIFY_IS_TRUE(page->Connections().FindName(L"EntryEnvironment").as<TextBox>().Text() == L"MODE=test");
        });
        invokeSidebarButton(page, L"EntryReset");
        TestOnUIThread([&]() {
            const auto directory = page->Connections().FindName(L"EntryDirectory").as<TextBox>();
            const auto env = page->Connections().FindName(L"EntryEnvironment").as<TextBox>();
            VERIFY_IS_TRUE(directory.Text().empty());
            VERIFY_IS_TRUE(env.Text().empty());
            VERIFY_IS_TRUE(std::wstring_view{ directory.PlaceholderText() }.find(L"C:\\QA") != std::wstring_view::npos);
            VERIFY_IS_TRUE(std::wstring_view{ env.PlaceholderText() }.find(L"QA") != std::wstring_view::npos);
            page->Connections().FindName(L"EntryAlias").as<TextBox>().Text(L"-oBadOption");
        });
        invokeSidebarButton(page, L"EntrySave");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionEditor").as<ScrollViewer>().Visibility() == Visibility::Visible);
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            const auto item = data.GetNamedObject(L"items").GetNamedObject(L"{6239a42c-1111-49a3-80bd-e8fdd045185c}");
            VERIFY_IS_TRUE(item.GetNamedString(L"env") == L"MODE=test");
        });
        invokeSidebarButton(page, L"EntryCancel");
    }

    void TabTests::ConnectionSidebarSaveAndInherit()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData("{}");
        const auto directory = CascadiaSettings::SettingsDirectory();
        auto page = _commonSetup();
        invokeSidebarButton(page, L"ConnectionGroups");
        TestOnUIThread([&]() {
            page->Connections().FindName(L"EntryName").as<TextBox>().Text(L"QA");
            page->Connections().FindName(L"EntryDirectory").as<TextBox>().Text(directory);
            page->Connections().FindName(L"EntryEnvironment").as<TextBox>().Text(L"MODE=test");
        });
        invokeSidebarButton(page, L"EntrySave");
        invokeSidebarButton(page, L"ConnectionAdd");
        TestOnUIThread([&]() {
            page->Connections().FindName(L"EntryName").as<TextBox>().Text(L"项目 One");
            page->Connections().FindName(L"EntryGroup").as<TextBox>().Text(L"QA");
            VERIFY_IS_TRUE(page->Connections().FindName(L"EntryReset").as<Button>().IsEnabled());
        });
        invokeSidebarButton(page, L"EntrySave");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionEditor").as<ScrollViewer>().Visibility() == Visibility::Collapsed);
            const auto data = TerminalConnections::load(directory);
            const auto items = data.GetNamedObject(L"items");
            VERIFY_ARE_EQUAL(1u, items.Size());
            const auto pair = items.First().Current();
            const winrt::guid id{ pair.Key() };
            VERIFY_IS_TRUE(id != winrt::guid{});
            const auto item = pair.Value().GetObject();
            VERIFY_IS_TRUE(item.GetNamedString(L"name") == L"项目 One");
            VERIFY_IS_TRUE(item.GetNamedString(L"group") == L"QA");
            VERIFY_IS_TRUE(item.GetNamedString(L"directory").empty());
            const auto group = data.GetNamedObject(L"groups").GetNamedObject(L"QA");
            VERIFY_IS_TRUE(TerminalConnections::effective(item, group, L"directory") == directory);
            VERIFY_IS_TRUE(TerminalConnections::effective(item, group, L"env") == L"MODE=test");
        });

        // Clearing a group's only directory must not orphan its local projects.
        invokeSidebarButton(page, L"ConnectionGroups");
        TestOnUIThread([&]() {
            page->Connections().FindName(L"EntryName").as<TextBox>().Text(L"QA");
            page->Connections().FindName(L"EntryDirectory").as<TextBox>().Text(L"");
        });
        invokeSidebarButton(page, L"EntrySave");
        TestOnUIThread([&]() {
            const auto group = TerminalConnections::load(directory).GetNamedObject(L"groups").GetNamedObject(L"QA");
            VERIFY_IS_TRUE(group.GetNamedString(L"directory") == directory);
            VERIFY_IS_TRUE(page->Connections().FindName(L"ConnectionEditor").as<ScrollViewer>().Visibility() == Visibility::Visible);
        });
    }

    void TabTests::ConnectionSidebarToolSections()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData("{}");
        CascadiaSettings settings{ LR"({
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                { "name": "Default", "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" },
                { "name": "Test SSH", "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}" }
            ]
        })", {} };
        settings.ActiveProfiles().GetAt(1).Source(L"Windows.Terminal.SSH");
        settings.ActiveProfiles().GetAt(1).Commandline(LR"("ssh.exe" qa-host)");
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page;
        _initializeTerminalPage(page, settings);
        TestOnUIThread([&]() {
            page->Connections().FindName(L"ConnectionSearch").as<TextBox>().Text(L"qa-host");
        });
        invokeSidebarButton(page, L"ToolOpen");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            const auto files = sidebar.FindName(L"RemoteFiles").as<ListView>();
            sidebar.UpdateLayout();
            for (auto name : { L"CredentialTab", L"ForwardTab", L"SftpTab" })
            {
                VERIFY_IS_TRUE(sidebar.FindName(name).as<RadioButton>().ActualWidth() >= 80);
            }
            VERIFY_IS_NOT_NULL(files.ItemTemplate());
            VERIFY_IS_NOT_NULL(sidebar.FindName(L"TransferLog").as<ListView>().ItemTemplate());
            VERIFY_IS_TRUE(files.AllowDrop());
            const auto credentials = sidebar.FindName(L"CredentialSection").as<StackPanel>();
            const auto forwards = sidebar.FindName(L"ForwardSection").as<StackPanel>();
            const auto sftp = sidebar.FindName(L"SftpSection").as<StackPanel>();
            VERIFY_IS_TRUE(credentials.Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(forwards.Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(sftp.Visibility() == Visibility::Collapsed);
            sidebar.FindName(L"ForwardTab").as<RadioButton>().IsChecked(true);
            VERIFY_IS_TRUE(credentials.Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(forwards.Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sftp.Visibility() == Visibility::Collapsed);
        });
        invokeSidebarButton(page, L"ForwardSave");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"ForwardFeedback").as<Grid>().Visibility() == Visibility::Visible);
        });
        invokeSidebarButton(page, L"ToolTunnel");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"ForwardMessage").as<TextBlock>().Text() == L"请填写有效主机和 1–65535 的端口号。");
            VERIFY_IS_TRUE(sidebar.FindName(L"ToolFeedback").as<Grid>().Visibility() == Visibility::Collapsed);
            sidebar.FindName(L"SftpTab").as<RadioButton>().IsChecked(true);
            VERIFY_IS_TRUE(sidebar.FindName(L"ForwardSection").as<StackPanel>().Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(sidebar.FindName(L"SftpSection").as<StackPanel>().Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sidebar.FindName(L"PathBar").as<Grid>().Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sidebar.FindName(L"RemotePath").as<TextBox>().Visibility() == Visibility::Collapsed);
        });
        invokeSidebarButton(page, L"EditRemotePath");
        TestOnUIThread([&]() {
            const auto path = page->Connections().FindName(L"RemotePath").as<TextBox>();
            VERIFY_IS_TRUE(path.Visibility() == Visibility::Visible);
            path.Text(L"/资料 1/日志/2026/");
        });
        // No bound credential. Navigation must not initiate a connection.
        invokeSidebarButton(page, L"FileList");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            const auto crumbs = sidebar.FindName(L"RemoteBreadcrumbs").as<winrt::MUX::Controls::BreadcrumbBar>().ItemsSource().as<IVector<winrt::IInspectable>>();
            VERIFY_ARE_EQUAL(4u, crumbs.Size());
            VERIFY_IS_TRUE(winrt::unbox_value<winrt::hstring>(crumbs.GetAt(0)) == L"/");
            VERIFY_IS_TRUE(winrt::unbox_value<winrt::hstring>(crumbs.GetAt(1)) == L"资料 1");
            VERIFY_IS_TRUE(winrt::unbox_value<winrt::hstring>(crumbs.GetAt(3)) == L"2026");
            VERIFY_IS_TRUE(sidebar.FindName(L"TransferFeedback").as<Grid>().Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sidebar.FindName(L"TransferProgress").as<ProgressBar>().Visibility() == Visibility::Collapsed);

            // Binding the actual projected collection is important: an ItemTemplate
            // alone does not guarantee the ListView can enumerate the typed rows.
            const auto impl = winrt::get_self<winrt::TerminalApp::implementation::ConnectionSidebar>(sidebar);
            const auto list = sidebar.FindName(L"RemoteFiles").as<ListView>();
            std::vector<RemoteFileItem> rows;
            for (uint32_t i = 0; i < 100; ++i)
            {
                rows.push_back(winrt::make<winrt::TerminalApp::implementation::RemoteFileItem>(
                    L"资料 " + winrt::to_hstring(i), i == 0, i == 0 ? L"文件夹" : L"0 B", L"—"));
            }
            impl->_setListing(std::move(rows), L"/资料 1/日志/2026/", L"fixture");
            VERIFY_ARE_EQUAL(100u, list.Items().Size());
            const auto folder = list.Items().GetAt(0).as<RemoteFileItem>();
            VERIFY_IS_TRUE(folder.IsFolder());
            list.SelectedIndex(99);
            list.ScrollIntoView(list.SelectedItem());
            list.UpdateLayout();
            const auto file = list.SelectedItem().as<RemoteFileItem>();
            VERIFY_IS_TRUE(!file.IsFolder() && file.Name() == L"资料 99");
            VERIFY_IS_TRUE(file.SizeText() == L"0 B" && file.ModifiedText() == L"—");
            VERIFY_IS_TRUE(folder.Glyph() != file.Glyph());
        });
        invokeSidebarButton(page, L"FileUp");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"RemotePath").as<TextBox>().Text() == L"/资料 1/日志");
            VERIFY_ARE_EQUAL(0u, page->Connections().FindName(L"RemoteFiles").as<ListView>().Items().Size());
        });
        invokeSidebarButton(page, L"ToolBack");
        invokeSidebarButton(page, L"ToolOpen");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"TransferFeedback").as<Grid>().Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(sidebar.FindName(L"ForwardFeedback").as<Grid>().Visibility() == Visibility::Collapsed);
            VERIFY_IS_TRUE(sidebar.FindName(L"RemotePath").as<TextBox>().Text() == L"/");
        });
    }

    void TabTests::ConnectionSidebarDiscoveredHostGroup()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData("{}");
        constexpr auto id = L"{6239a42c-2222-49a3-80bd-e8fdd045185c}";
        CascadiaSettings settings{ LR"({
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                { "name": "Default", "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" },
                { "name": "Renamed host", "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}" }
            ]
        })", {} };
        settings.ActiveProfiles().GetAt(1).Source(L"Windows.Terminal.SSH");
        settings.ActiveProfiles().GetAt(1).Commandline(LR"("ssh.exe" qa-host)");
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page;
        _initializeTerminalPage(page, settings);
        TestOnUIThread([&]() {
            page->Connections().FindName(L"ConnectionSearch").as<TextBox>().Text(L"qa-host");
            const auto item = page->Connections().FindName(L"ConnectionList").as<ListView>().SelectedItem().as<ConnectionItem>();
            VERIFY_IS_NOT_NULL(item);
            VERIFY_IS_TRUE(item.IsSsh());
            VERIFY_IS_TRUE(item.Id() == id);
            VERIFY_IS_TRUE(item.Label() == L"Renamed host");
            VERIFY_IS_TRUE(item.Detail() == L"SSH · qa-host");
        });
        invokeSidebarButton(page, L"ToolOpen");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"ToolPanel").as<ScrollViewer>().Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sidebar.FindName(L"ToolTarget").as<TextBlock>().Text() == L"SSH  /  qa-host");
            sidebar.FindName(L"FileUser").as<TextBox>().Text(L"fixture");
            sidebar.FindName(L"FilePin").as<TextBox>().Text(L"SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            sidebar.FindName(L"ToolPassword").as<PasswordBox>().Password(L"temporary-test-value");
        });
        invokeSidebarButton(page, L"ToolSave");
        winrt::hstring savedCredential;
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_TRUE(data.GetNamedObject(L"credentials").HasKey(id));
            savedCredential = data.GetNamedObject(L"credentials").GetNamedString(id);
            VERIFY_IS_TRUE(std::wstring_view{ data.Stringify() }.find(L"temporary-test-value") == std::wstring_view::npos);
            VERIFY_IS_TRUE(page->Connections().FindName(L"ToolPassword").as<PasswordBox>().Password().empty());
            VERIFY_IS_TRUE(page->Connections().FindName(L"ToolFeedback").as<Grid>().Visibility() == Visibility::Visible);
        });
        invokeSidebarButton(page, L"ToolBack");
        invokeSidebarButton(page, L"ToolOpen");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"SftpSection").as<StackPanel>().Visibility() == Visibility::Visible);
            sidebar.FindName(L"CredentialTab").as<RadioButton>().IsChecked(true);
        });
        // A malformed fingerprint must not replace a previously usable credential.
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            sidebar.FindName(L"FilePin").as<TextBox>().Text(L"SHA256:!AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            sidebar.FindName(L"ToolPassword").as<PasswordBox>().Password(winrt::to_hstring(winrt::guid{}));
        });
        invokeSidebarButton(page, L"ToolSave");
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_TRUE(data.GetNamedObject(L"credentials").GetNamedString(id) == savedCredential);
            VERIFY_IS_TRUE(page->Connections().FindName(L"ToolPassword").as<PasswordBox>().Password().empty());
            page->Connections().FindName(L"FilePin").as<TextBox>().Text(L"SHA256:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA");
            page->Connections().FindName(L"FilePort").as<TextBox>().Text(L"2222");
            page->Connections().FindName(L"SftpTab").as<RadioButton>().IsChecked(true);
        });
        invokeSidebarButton(page, L"FileList");
        TestOnUIThread([&]() {
            VERIFY_IS_TRUE(page->Connections().FindName(L"TransferState").as<TextBlock>().Text() == L"请核对主机、端口、用户名和指纹，选择密钥或保存密码后读取目录。");
            page->Connections().FindName(L"CredentialTab").as<RadioButton>().IsChecked(true);
        });
        invokeSidebarButton(page, L"ToolErase");
        WSADATA socketData{};
        VERIFY_ARE_EQUAL(0, WSAStartup(MAKEWORD(2, 2), &socketData));
        const auto cleanup = wil::scope_exit([] { WSACleanup(); });
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        {
            const auto sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            const auto closeSocket = wil::scope_exit([&] { closesocket(sock); });
            VERIFY_ARE_EQUAL(0, ::bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)));
            int size = sizeof(addr);
            VERIFY_ARE_EQUAL(0, getsockname(sock, reinterpret_cast<sockaddr*>(&addr), &size));
            VERIFY_ARE_EQUAL(0, listen(sock, 1));
            const auto port = ntohs(addr.sin_port);
            // TestHostApp cannot enumerate the system TCP table. Check ownership in the desktop loopback suite.
            VERIFY_IS_TRUE(TerminalConnections::checkLoopbackPort(port) != 0);
            TestOnUIThread([&]() {
                const auto sidebar = page->Connections();
                sidebar.FindName(L"ForwardTab").as<RadioButton>().IsChecked(true);
                sidebar.FindName(L"ToolLocal").as<TextBox>().Text(winrt::to_hstring(port));
                sidebar.FindName(L"ToolHost").as<TextBox>().Text(L"db");
                sidebar.FindName(L"ToolRemote").as<TextBox>().Text(L"80");
            });
            invokeSidebarButton(page, L"ForwardSave");
            TestOnUIThread([&]() {
                const auto sidebar = page->Connections();
                const auto list = sidebar.FindName(L"ForwardList").as<ComboBox>();
                VERIFY_IS_TRUE(list.Items().Size() == 1);
                sidebar.FindName(L"ToolHost").as<TextBox>().Text(L"");
                list.SelectedIndex(0);
                VERIFY_IS_TRUE(sidebar.FindName(L"ToolHost").as<TextBox>().Text() == L"db");
            });
            invokeSidebarButton(page, L"ToolTunnel");
            TestOnUIThread([&]() {
                VERIFY_IS_FALSE(page->Connections().FindName(L"ForwardMessage").as<TextBlock>().Text().empty());
            });
            invokeSidebarButton(page, L"ForwardRemove");
            TestOnUIThread([&]() {
                VERIFY_IS_TRUE(page->Connections().FindName(L"ForwardList").as<ComboBox>().Items().Size() == 0);
            });
        }
        VERIFY_ARE_EQUAL(0, TerminalConnections::checkLoopbackPort(ntohs(addr.sin_port)));
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_FALSE(data.GetNamedObject(L"credentials").HasKey(id));
        });
        invokeSidebarButton(page, L"ToolBack");
        invokeSidebarButton(page, L"ConnectionEdit");
        TestOnUIThread([&]() {
            const auto sidebar = page->Connections();
            VERIFY_IS_TRUE(sidebar.FindName(L"ConnectionEditor").as<ScrollViewer>().Visibility() == Visibility::Visible);
            VERIFY_IS_TRUE(sidebar.FindName(L"EntryName").as<TextBox>().IsReadOnly());
            VERIFY_IS_TRUE(sidebar.FindName(L"EntryAlias").as<TextBox>().Visibility() == Visibility::Collapsed);
            sidebar.FindName(L"EntryGroup").as<TextBox>().Text(L"服务器");
        });
        invokeSidebarButton(page, L"EntrySave");
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_TRUE(data.GetNamedObject(L"sshGroups").GetNamedString(id) == L"服务器");
            VERIFY_IS_FALSE(TerminalConnections::section(data, L"items").HasKey(id));
            page->SetSettings(settings, true);
            page->Connections().FindName(L"ConnectionSearch").as<TextBox>().Text(L"服务器");
            VERIFY_ARE_EQUAL(1u, page->Connections().FindName(L"ConnectionList").as<ListView>().Items().Size());
        });
        invokeSidebarButton(page, L"ConnectionEdit");
        TestOnUIThread([&]() {
            const auto group = page->Connections().FindName(L"EntryGroup").as<TextBox>();
            VERIFY_IS_TRUE(group.Text() == L"服务器");
            group.Text(L"");
        });
        invokeSidebarButton(page, L"EntrySave");
        TestOnUIThread([&]() {
            const auto data = TerminalConnections::load(CascadiaSettings::SettingsDirectory());
            VERIFY_IS_FALSE(data.GetNamedObject(L"sshGroups").HasKey(id));
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
        });
    }

    void TabTests::ConnectionSidebarMenuAndKeyboard()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        const auto restore = testConnectionData(R"({
            "items": {
                "{6239a42c-2222-49a3-80bd-e8fdd045185c}": { "name": "One", "group": "QA" },
                "{6239a42c-3333-49a3-80bd-e8fdd045185c}": { "name": "Two", "group": "QA" }
            }
        })");
        CascadiaSettings settings{ LR"({
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [
                { "name": "Default", "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" },
                { "name": "QA / One", "guid": "{6239a42c-2222-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" },
                { "name": "QA / Two", "guid": "{6239a42c-3333-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" }
            ],
            "actions": [
                { "id": "Test.OpenProject", "command": { "action": "newTab", "profile": "QA / Two" } }
            ],
            "keybindings": [ { "keys": "ctrl+shift+y", "id": "Test.OpenProject" } ]
        })", {} };
        settings.ActiveProfiles().GetAt(1).Source(TerminalConnections::source);
        settings.ActiveProfiles().GetAt(2).Source(TerminalConnections::source);
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page;
        _initializeTerminalPage(page, settings);

        TestOnUIThread([&]() {
            bool found = false;
            for (const auto& item : page->_newTabButton.Flyout().as<MenuFlyout>().Items())
            {
                if (const auto folder = item.try_as<MenuFlyoutSubItem>(); folder && folder.Text() == L"QA")
                {
                    VERIFY_ARE_EQUAL(2u, folder.Items().Size());
                    found = true;
                }
            }
            VERIFY_IS_TRUE(found);
        });

        invokeSidebarButton(page, L"ConnectionsToggle");
        const auto initialized = std::make_shared<wil::unique_handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        VERIFY_IS_TRUE(initialized->is_valid());
        TestOnUIThread([&]() {
            const winrt::Microsoft::Terminal::Control::KeyChord chord{ true, false, true, false, 'Y', 0 };
            VERIFY_IS_TRUE(page->_bindings->TryKeyChord(chord));
            VERIFY_ARE_EQUAL(2u, page->_tabs.Size());
            const auto tab = page->_GetTabImpl(page->_tabs.GetAt(1));
            VERIFY_IS_TRUE(tab->GetFocusedProfile().Name() == L"QA / Two");
            // The terminal's parser is created only when XAML lays out its panel.
            tab->GetActiveTerminalControl().Initialized([initialized](auto&&, auto&&) { SetEvent(initialized->get()); });
            // The UAP test host does not always propagate TabView selection.
            page->_tabView.SelectedItem(tab->TabViewItem());
            page->_UpdatedSelectedTab(page->_tabs.GetAt(1));
            page->UpdateLayout();
            VERIFY_IS_TRUE(tab->GetActiveTerminalControl().ActualWidth() > 0);
        });
        VERIFY_ARE_EQUAL(WAIT_OBJECT_0, WaitForSingleObject(initialized->get(), 5000));
        TestOnUIThread([&]() {
            // Exercise both input paths without touching the system clipboard.
            using winrt::Microsoft::Terminal::Control::WriteInputStringType;
            const auto control = page->_GetTabImpl(page->_tabs.GetAt(1))->GetActiveTerminalControl();
            control.Connection(winrt::Microsoft::Terminal::TerminalConnection::EchoConnection{});
            control.WriteInputString(L"中文", WriteInputStringType::Raw);
            control.WriteInputString(L"粘贴", WriteInputStringType::Clipboard);
            const auto contents = control.ReadEntireBuffer();
            VERIFY_IS_TRUE(std::wstring_view{ contents }.find(L"中文粘贴") != std::wstring_view::npos);
        });
    }

    struct QuickCommandPresenter : winrt::implements<QuickCommandPresenter, IDialogPresenter>
    {
        winrt::Windows::Foundation::IAsyncOperation<ContentDialogResult> ShowDialog(const ContentDialog& dialog)
        {
            return dialog.ShowAsync();
        }
    };

    void TabTests::QuickCommandIsolation()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        using namespace winrt::Microsoft::Terminal::TerminalConnection;
        CascadiaSettings settings{ LR"({
            "defaultProfile": "{6239a42c-1111-49a3-80bd-e8fdd045185c}",
            "profiles": [{ "name": "Same", "guid": "{6239a42c-1111-49a3-80bd-e8fdd045185c}", "closeOnExit": "never" }],
            "actions": [
                { "name": "Again", "command": { "action": "sendInput", "input": "wrong" } },
                { "name": "Outer", "commands": [
                    { "name": "Ignore", "command": "newTab" },
                    { "name": "Unsafe", "command": { "action": "sendInput", "input": "echo stop\r" } },
                    { "name": "Deep", "commands": [
                        { "name": "Again", "command": { "action": "sendInput", "input": "  echo 中文  " } }
                    ] }
                ] }
            ]
        })", {} };
        winrt::com_ptr<winrt::TerminalApp::implementation::TerminalPage> page;
        _initializeTerminalPage(page, settings);
        const auto presenter = winrt::make<QuickCommandPresenter>();
        EchoConnection first;
        EchoConnection second;
        std::wstring received;
        const auto listener = second.TerminalOutput(winrt::auto_revoke, [&](const winrt::array_view<const char16_t> data) {
            received.append(winrt_array_to_wstring_view(data));
        });
        const auto other = first.TerminalOutput(winrt::auto_revoke, [](const auto&) { VERIFY_FAIL(L"Input reached sibling"); });
        TestOnUIThread([&] {
            page->WindowActivated(true);
            page->_GetActiveControl().Connection(first);
            ActionEventArgs eventArgs{ SplitPaneArgs{ SplitType::Duplicate } };
            page->_HandleSplitPane(nullptr, eventArgs);
            page->UpdateLayout();
            VERIFY_ARE_EQUAL(2, page->_GetFocusedTabImpl()->GetLeafPaneCount());
        });
        TestOnUIThread([&] {
            page->_GetActiveControl().Connection(second);
            // The public entry must reject even a connected echo sink.
            page->_ShowQuickCommands();
            VERIFY_IS_FALSE(page->_quickCommandsOpen);
            const auto [wrapped, mirror] = OpenDebugTapConnection(second);
            for (const auto& proxy : { wrapped, mirror })
            {
                page->_GetActiveControl().Connection(proxy);
                VERIFY_IS_TRUE(proxy.State() == ConnectionState::Connected);
                page->_ShowQuickCommands();
                VERIFY_IS_FALSE(page->_quickCommandsOpen);
            }
            page->_GetActiveControl().Connection(second);
            VERIFY_IS_TRUE(received.empty());
            page->DialogPresenter(presenter);
        });
        const auto waitFor = [&](auto predicate) {
            bool ready = false;
            for (int i = 0; i < 100 && !ready; ++i)
            {
                Sleep(30);
                TestOnUIThread([&] { ready = predicate(); });
            }
            VERIFY_IS_TRUE(ready);
        };
        const auto open = [&] {
            // Inject a controlled sink after the production ConPTY type check.
            TestOnUIThread([&] { page->_PreviewQuickCommands(second); });
            waitFor([&] { return page->QuickTree() && page->QuickTree().IsLoaded(); });
            TestOnUIThread([&] {
                VERIFY_ARE_EQUAL(2u, page->QuickTree().RootNodes().Size());
                VERIFY_IS_FALSE(page->QuickInsert().IsEnabled());
                page->QuickSearch().Text(L"deep");
                page->QuickTree().UpdateLayout();
                const auto roots = page->QuickTree().RootNodes();
                VERIFY_ARE_EQUAL(1u, roots.Size());
                const auto group = roots.GetAt(0).Children();
                VERIFY_ARE_EQUAL(1u, group.Size());
                const auto leaf = group.GetAt(0).Children().GetAt(0);
                const auto container = page->QuickTree().ContainerFromNode(leaf).try_as<UIElement>();
                VERIFY_IS_NOT_NULL(container);
                const auto peer = Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(container);
                peer.GetPattern(Automation::Peers::PatternInterface::Invoke).as<Automation::Provider::IInvokeProvider>().Invoke();
            });
            waitFor([&] { return page->QuickInsert().IsEnabled(); });
            TestOnUIThread([&] {
                VERIFY_IS_TRUE(page->QuickPreview().Text() == L"  echo 中文  ");
                VERIFY_IS_TRUE(page->QuickStatus().Text() == L"Outer / Deep / Again");
                VERIFY_IS_TRUE(received.empty());
            });
        };
        // During split layout focus can briefly return to the sibling. Wait for
        // the target leaf so we test cancellation, not the wrong-pane guard.
        waitFor([&] {
            const auto control = page->_GetFocusedTabImpl()->GetActivePane()->GetTerminalControl();
            return control && control.Connection() == second;
        });

        // Toggling back while the snippet lookup is pending must not revive it.
        TestOnUIThread([&] {
            page->_PreviewQuickCommands(second);
            VERIFY_IS_TRUE(page->_quickCommandsOpen);
            const auto tab = page->_GetFocusedTabImpl();
            tab->ToggleBroadcastInput();
            tab->ToggleBroadcastInput();
        });
        waitFor([&] { return !page->_quickCommandsOpen; });
        open();
        TestOnUIThread([&] {
            page->QuickSearch().Text(L"nothing");
            VERIFY_IS_FALSE(page->QuickInsert().IsEnabled());
            page->QuickCommandsDialog().Hide();
        });
        waitFor([&] { return !page->_quickCommandsOpen; });
        open();
        TestOnUIThread([&] { page->_GetFocusedTabImpl()->ToggleBroadcastInput(); });
        waitFor([&] { return !page->_quickCommandsOpen; });
        TestOnUIThread([&] { page->_GetFocusedTabImpl()->ToggleBroadcastInput(); });
        const auto insert = [&](bool cancel = false) {
            TestOnUIThread([&] {
                const auto invoke = [](const Button& button) {
                    const auto peer = Automation::Peers::FrameworkElementAutomationPeer::CreatePeerForElement(button);
                    peer.GetPattern(Automation::Peers::PatternInterface::Invoke).as<Automation::Provider::IInvokeProvider>().Invoke();
                };
                invoke(page->QuickInsert());
                if (cancel)
                {
                    invoke(page->QuickCancel());
                }
            });
            waitFor([&] { return !page->_quickCommandsOpen; });
        };

        // Cancellation wins over an insertion queued in the same UI turn.
        open();
        insert(true);
        TestOnUIThread([&] { VERIFY_IS_TRUE(received.empty()); });

        // A new connection can report the same Connected state as the old one.
        // Invoking the stale preview must reach neither side of the tap.
        open();
        const auto [wrapped, mirror] = OpenDebugTapConnection(second);
        TestOnUIThread([&] { page->_GetActiveControl().Connection(mirror); });
        insert();
        TestOnUIThread([&] {
            VERIFY_IS_TRUE(received.empty());
            page->_GetActiveControl().Connection(second);
        });

        open();
        insert();
        TestOnUIThread([&] { VERIFY_IS_TRUE(received == L"  echo 中文  "); });
    }

    void TabTests::TryZoomPane()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        auto page = _commonSetup();

        Log::Comment(L"Create a second pane");
        auto result = RunOnUIThread([&page]() {
            SplitPaneArgs args{ SplitType::Duplicate };
            ActionEventArgs eventArgs{ args };
            page->_HandleSplitPane(nullptr, eventArgs);
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));

            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Zoom in on the pane");
        result = RunOnUIThread([&page]() {
            ActionEventArgs eventArgs{};
            page->_HandleTogglePaneZoom(nullptr, eventArgs);
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_TRUE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Zoom out of the pane");
        result = RunOnUIThread([&page]() {
            ActionEventArgs eventArgs{};
            page->_HandleTogglePaneZoom(nullptr, eventArgs);
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::MoveFocusFromZoomedPane()
    {
        auto page = _commonSetup();

        Log::Comment(L"Create a second pane");
        auto result = RunOnUIThread([&page]() {
            // Set up action
            SplitPaneArgs args{ SplitType::Duplicate };
            ActionEventArgs eventArgs{ args };
            page->_HandleSplitPane(nullptr, eventArgs);
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));

            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Zoom in on the pane");
        result = RunOnUIThread([&page]() {
            // Set up action
            ActionEventArgs eventArgs{};

            page->_HandleTogglePaneZoom(nullptr, eventArgs);

            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_TRUE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Move focus. We should still be zoomed.");
        result = RunOnUIThread([&page]() {
            // Set up action
            MoveFocusArgs args{ FocusDirection::Left };
            ActionEventArgs eventArgs{ args };

            page->_HandleMoveFocus(nullptr, eventArgs);

            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_TRUE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::CloseZoomedPane()
    {
        auto page = _commonSetup();

        Log::Comment(L"Create a second pane");
        auto result = RunOnUIThread([&page]() {
            // Set up action
            SplitPaneArgs args{ SplitType::Duplicate };
            ActionEventArgs eventArgs{ args };
            page->_HandleSplitPane(nullptr, eventArgs);
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));

            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Zoom in on the pane");
        result = RunOnUIThread([&page]() {
            // Set up action
            ActionEventArgs eventArgs{};

            page->_HandleTogglePaneZoom(nullptr, eventArgs);

            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(2, firstTab->GetLeafPaneCount());
            VERIFY_IS_TRUE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        Log::Comment(L"Close Pane. This should cause us to un-zoom, and remove the second pane from the tree");
        result = RunOnUIThread([&page]() {
            // Set up action
            ActionEventArgs eventArgs{};

            page->_HandleClosePane(nullptr, eventArgs);

            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);

        // The close animation runs on the UI thread and can start several
        // frames after the action. Wait off that thread for the actual removal.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 2 };
        bool closed = false;
        while (!closed && std::chrono::steady_clock::now() < deadline)
        {
            Sleep(20);
            TestOnUIThread([&]() {
                closed = page->_GetTabImpl(page->_tabs.GetAt(0))->GetLeafPaneCount() == 1;
            });
        }

        Log::Comment(L"Check to ensure there's only one pane left.");

        result = RunOnUIThread([&page]() {
            auto firstTab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(1, firstTab->GetLeafPaneCount());
            VERIFY_IS_FALSE(firstTab->IsZoomed());
        });
        VERIFY_SUCCEEDED(result);
    }

    void TabTests::SwapPanes()
    {
        auto page = _commonSetup();

        Log::Comment(L"Setup 4 panes.");
        // Create the following layout
        // -------------------
        // |   1    |   2    |
        // |        |        |
        // -------------------
        // |   3    |   4    |
        // |        |        |
        // -------------------
        uint32_t firstId = 0, secondId = 0, thirdId = 0, fourthId = 0;
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(1u, page->_tabs.Size());
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            firstId = tab->_activePane->Id().value();
            // We start with 1 tab, split vertically to get
            // -------------------
            // |   1    |   2    |
            // |        |        |
            // -------------------
            page->_SplitPane(nullptr, SplitDirection::Right, 0.5f, page->_MakePane(nullptr, page->_GetFocusedTab(), nullptr));
            secondId = tab->_activePane->Id().value();
        });
        Sleep(250);
        TestOnUIThread([&]() {
            // After this the `2` pane is focused, go back to `1` being focused
            page->_MoveFocus(FocusDirection::Left);
        });
        Sleep(250);
        TestOnUIThread([&]() {
            // Split again to make the 3rd tab
            // -------------------
            // |   1    |        |
            // |        |        |
            // ---------|   2    |
            // |   3    |        |
            // |        |        |
            // -------------------
            page->_SplitPane(nullptr, SplitDirection::Down, 0.5f, page->_MakePane(nullptr, page->_GetFocusedTab(), nullptr));
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            // Split again to make the 3rd tab
            thirdId = tab->_activePane->Id().value();
        });
        Sleep(250);
        TestOnUIThread([&]() {
            // After this the `3` pane is focused, go back to `2` being focused
            page->_MoveFocus(FocusDirection::Right);
        });
        Sleep(250);
        TestOnUIThread([&]() {
            // Split to create the final pane
            // -------------------
            // |   1    |   2    |
            // |        |        |
            // -------------------
            // |   3    |   4    |
            // |        |        |
            // -------------------
            page->_SplitPane(nullptr, SplitDirection::Down, 0.5f, page->_MakePane(nullptr, page->_GetFocusedTab(), nullptr));
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            fourthId = tab->_activePane->Id().value();
        });

        Sleep(250);
        TestOnUIThread([&]() {
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(4, tab->GetLeafPaneCount());
            // just to be complete, make sure we actually have 4 different ids
            VERIFY_ARE_NOT_EQUAL(firstId, fourthId);
            VERIFY_ARE_NOT_EQUAL(secondId, fourthId);
            VERIFY_ARE_NOT_EQUAL(thirdId, fourthId);
            VERIFY_ARE_NOT_EQUAL(firstId, thirdId);
            VERIFY_ARE_NOT_EQUAL(secondId, thirdId);
            VERIFY_ARE_NOT_EQUAL(firstId, secondId);
        });

        // Gratuitous use of sleep to make sure that the UI has updated properly
        // after each operation.
        Sleep(250);
        // Now try to move the pane through the tree
        Log::Comment(L"Move pane to the left. This should swap panes 3 and 4");
        // -------------------
        // |   1    |   2    |
        // |        |        |
        // -------------------
        // |   4    |   3    |
        // |        |        |
        // -------------------
        TestOnUIThread([&]() {
            // Set up action
            SwapPaneArgs args{ FocusDirection::Left };
            ActionEventArgs eventArgs{ args };

            page->_HandleSwapPane(nullptr, eventArgs);
        });

        Sleep(250);

        TestOnUIThread([&]() {
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(4, tab->GetLeafPaneCount());
            // Our currently focused pane should be `4`
            VERIFY_ARE_EQUAL(fourthId, tab->_activePane->Id().value());

            // Inspect the tree to make sure we swapped
            VERIFY_ARE_EQUAL(fourthId, tab->_rootPane->_firstChild->_secondChild->Id().value());
            VERIFY_ARE_EQUAL(thirdId, tab->_rootPane->_secondChild->_secondChild->Id().value());
        });

        Sleep(250);

        Log::Comment(L"Move pane to up. This should swap panes 1 and 4");
        // -------------------
        // |   4    |   2    |
        // |        |        |
        // -------------------
        // |   1    |   3    |
        // |        |        |
        // -------------------
        TestOnUIThread([&]() {
            // Set up action
            SwapPaneArgs args{ FocusDirection::Up };
            ActionEventArgs eventArgs{ args };

            page->_HandleSwapPane(nullptr, eventArgs);
        });

        Sleep(250);

        TestOnUIThread([&]() {
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(4, tab->GetLeafPaneCount());
            // Our currently focused pane should be `4`
            VERIFY_ARE_EQUAL(fourthId, tab->_activePane->Id().value());

            // Inspect the tree to make sure we swapped
            VERIFY_ARE_EQUAL(fourthId, tab->_rootPane->_firstChild->_firstChild->Id().value());
            VERIFY_ARE_EQUAL(firstId, tab->_rootPane->_firstChild->_secondChild->Id().value());
        });

        Sleep(250);

        Log::Comment(L"Move pane to the right. This should swap panes 2 and 4");
        // -------------------
        // |   2    |   4    |
        // |        |        |
        // -------------------
        // |   1    |   3    |
        // |        |        |
        // -------------------
        TestOnUIThread([&]() {
            // Set up action
            SwapPaneArgs args{ FocusDirection::Right };
            ActionEventArgs eventArgs{ args };

            page->_HandleSwapPane(nullptr, eventArgs);
        });

        Sleep(250);

        TestOnUIThread([&]() {
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(4, tab->GetLeafPaneCount());
            // Our currently focused pane should be `4`
            VERIFY_ARE_EQUAL(fourthId, tab->_activePane->Id().value());

            // Inspect the tree to make sure we swapped
            VERIFY_ARE_EQUAL(fourthId, tab->_rootPane->_secondChild->_firstChild->Id().value());
            VERIFY_ARE_EQUAL(secondId, tab->_rootPane->_firstChild->_firstChild->Id().value());
        });

        Sleep(250);

        Log::Comment(L"Move pane down. This should swap panes 3 and 4");
        // -------------------
        // |   2    |   3    |
        // |        |        |
        // -------------------
        // |   1    |   4    |
        // |        |        |
        // -------------------
        TestOnUIThread([&]() {
            // Set up action
            SwapPaneArgs args{ FocusDirection::Down };
            ActionEventArgs eventArgs{ args };

            page->_HandleSwapPane(nullptr, eventArgs);
        });

        Sleep(250);

        TestOnUIThread([&]() {
            auto tab = page->_GetTabImpl(page->_tabs.GetAt(0));
            VERIFY_ARE_EQUAL(4, tab->GetLeafPaneCount());
            // Our currently focused pane should be `4`
            VERIFY_ARE_EQUAL(fourthId, tab->_activePane->Id().value());

            // Inspect the tree to make sure we swapped
            VERIFY_ARE_EQUAL(fourthId, tab->_rootPane->_secondChild->_secondChild->Id().value());
            VERIFY_ARE_EQUAL(thirdId, tab->_rootPane->_secondChild->_firstChild->Id().value());
        });
    }

    void TabTests::NextMRUTab()
    {
        // This is a test for GH#8025 - we want to make sure that MRU tab
        // ordering works correctly and that in-order/disabled switching works.
        //
        // Note: We test MRU ordering directly rather than going through the
        // command palette tab switcher, because the palette's anchor key
        // handling auto-dismisses when no modifier keys are held (which we
        // can't simulate in the test environment).

        auto page = _commonSetup();

        Log::Comment(L"Create Tab[1]");
        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 1 };
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(2u, page->_tabs.Size());

        Log::Comment(L"Create Tab[2]");
        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 2 };
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(3u, page->_tabs.Size());

        Log::Comment(L"Create Tab[3]");
        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 3 };
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(4u, page->_tabs.Size());

        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(3u, focusedIndex, L"Verify Tab[3] is focused");
        });

        Log::Comment(L"Select Tab[1]");
        TestOnUIThread([&page]() {
            page->_SelectTab(1);
        });

        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(1u, focusedIndex, L"Verify Tab[1] is focused");
        });

        // MRU order should now be: Tab[1], Tab[3], Tab[2], Tab[0]
        // Verify the MRU list directly.
        Log::Comment(L"Verify MRU order: MRU[0]=Tab[1], MRU[1]=Tab[3]");
        TestOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(4u, page->_mruTabs.Size());
            uint32_t mruIdx;
            page->_tabs.IndexOf(page->_mruTabs.GetAt(0), mruIdx);
            VERIFY_ARE_EQUAL(1u, mruIdx, L"MRU[0] should be Tab[1] (most recent)");
            page->_tabs.IndexOf(page->_mruTabs.GetAt(1), mruIdx);
            VERIFY_ARE_EQUAL(3u, mruIdx, L"MRU[1] should be Tab[3] (last tab added)");
        });

        Log::Comment(L"Select MRU[1]=Tab[3] directly");
        TestOnUIThread([&page]() {
            // The next MRU tab after Tab[1] is Tab[3]
            uint32_t nextMruIdx;
            page->_tabs.IndexOf(page->_mruTabs.GetAt(1), nextMruIdx);
            page->_SelectTab(nextMruIdx);
        });

        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(3u, focusedIndex, L"Verify Tab[3] is focused");
        });

        Log::Comment(L"Select MRU[1]=Tab[1] directly");
        TestOnUIThread([&page]() {
            uint32_t nextMruIdx;
            page->_tabs.IndexOf(page->_mruTabs.GetAt(1), nextMruIdx);
            page->_SelectTab(nextMruIdx);
        });

        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(1u, focusedIndex, L"Verify Tab[1] is focused");
        });

        // The Disabled tab switcher mode uses direct index-based switching
        // without the command palette, so it works in the test environment.
        Log::Comment(L"Change the tab switch order to not use the tab switcher (which is in-order always)");
        page->_settings.WindowSettingsDefaults().TabSwitcherMode(TabSwitcherMode::Disabled);

        Log::Comment(L"Switch to the next in-order tab: Tab[2]");
        TestOnUIThread([&page]() {
            page->_SelectNextTab(true, nullptr);
        });
        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(2u, focusedIndex, L"Verify Tab[2] is focused");
        });

        Log::Comment(L"Switch to the next in-order tab: Tab[3]");
        TestOnUIThread([&page]() {
            page->_SelectNextTab(true, nullptr);
        });
        TestOnUIThread([&page]() {
            auto focusedIndex = page->_GetFocusedTabIndex().value_or(-1);
            VERIFY_ARE_EQUAL(3u, focusedIndex, L"Verify Tab[3] is focused");
        });
    }

    void TabTests::VerifyCommandPaletteTabSwitcherOrder()
    {
        // This is a test for GH#8188 - we want to make sure that the MRU
        // ordering is correctly maintained as tabs are selected.
        //
        // Note: We verify MRU ordering directly rather than going through
        // the command palette tab switcher, because the palette's anchor key
        // handling auto-dismisses when no modifier keys are held (which we
        // can't simulate in the test environment).

        auto page = _commonSetup();

        Log::Comment(L"Create 3 additional tabs");
        RunOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 1 };
            page->_OpenNewTab(newTerminalArgs);
            page->_OpenNewTab(newTerminalArgs);
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(4u, page->_mruTabs.Size());

        Log::Comment(L"give alphabetical names to all tabs");
        TestOnUIThread([&page]() {
            page->_GetTabImpl(page->_tabs.GetAt(0))->Title(L"a");
        });
        TestOnUIThread([&page]() {
            page->_GetTabImpl(page->_tabs.GetAt(1))->Title(L"b");
        });
        TestOnUIThread([&page]() {
            page->_GetTabImpl(page->_tabs.GetAt(2))->Title(L"c");
        });
        TestOnUIThread([&page]() {
            page->_GetTabImpl(page->_tabs.GetAt(3))->Title(L"d");
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Sanity check the titles of our tabs are what we set them to.");

            VERIFY_ARE_EQUAL(L"a", page->_tabs.GetAt(0).Title());
            VERIFY_ARE_EQUAL(L"b", page->_tabs.GetAt(1).Title());
            VERIFY_ARE_EQUAL(L"c", page->_tabs.GetAt(2).Title());
            VERIFY_ARE_EQUAL(L"d", page->_tabs.GetAt(3).Title());

            // MRU order after creating Tab[0]-Tab[3]: MRU[0]=Tab[3], MRU[3]=Tab[0]
            VERIFY_ARE_EQUAL(L"d", page->_mruTabs.GetAt(0).Title());
            VERIFY_ARE_EQUAL(L"c", page->_mruTabs.GetAt(1).Title());
            VERIFY_ARE_EQUAL(L"b", page->_mruTabs.GetAt(2).Title());
            VERIFY_ARE_EQUAL(L"a", page->_mruTabs.GetAt(3).Title());
        });

        Log::Comment(L"Select Tab[0] through Tab[3] to establish MRU order");
        RunOnUIThread([&page]() {
            page->_UpdatedSelectedTab(page->_tabs.GetAt(0));
            page->_UpdatedSelectedTab(page->_tabs.GetAt(1));
            page->_UpdatedSelectedTab(page->_tabs.GetAt(2));
            page->_UpdatedSelectedTab(page->_tabs.GetAt(3));
        });

        Log::Comment(L"Verify MRU order: MRU[0]='d', MRU[1]='c', MRU[2]='b', MRU[3]='a'");
        VERIFY_ARE_EQUAL(4u, page->_mruTabs.Size());
        VERIFY_ARE_EQUAL(L"d", page->_mruTabs.GetAt(0).Title());
        VERIFY_ARE_EQUAL(L"c", page->_mruTabs.GetAt(1).Title());
        VERIFY_ARE_EQUAL(L"b", page->_mruTabs.GetAt(2).Title());
        VERIFY_ARE_EQUAL(L"a", page->_mruTabs.GetAt(3).Title());

        Log::Comment(L"Select Tab[2]='c' (MRU[1] after 'd')");
        TestOnUIThread([&page]() {
            page->_SelectTab(2);
        });

        Log::Comment(L"Verify MRU order updated: MRU[0]='c', MRU[1]='d', MRU[2]='b', MRU[3]='a'");
        TestOnUIThread([&page]() {
            VERIFY_ARE_EQUAL(L"c", page->_mruTabs.GetAt(0).Title());
            VERIFY_ARE_EQUAL(L"d", page->_mruTabs.GetAt(1).Title());
            VERIFY_ARE_EQUAL(L"b", page->_mruTabs.GetAt(2).Title());
            VERIFY_ARE_EQUAL(L"a", page->_mruTabs.GetAt(3).Title());
        });
    }

    void TabTests::TestWindowRenameSuccessful()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        auto page = _commonSetup();
        page->RenameWindowRequested([&page, this](auto&&, const winrt::TerminalApp::RenameWindowRequestedArgs args) {
            // In the real terminal, this would bounce up to the monarch and
            // come back down. Instead, immediately call back and set the name.
            //
            // This replicates how TerminalWindow works
            _windowProperties->WindowName(args.ProposedName());
        });

        auto windowNameChanged = false;
        _windowProperties->PropertyChanged([&page, &windowNameChanged](auto&&, const winrt::WUX::Data::PropertyChangedEventArgs& args) mutable {
            if (args.PropertyName() == L"WindowNameForDisplay")
            {
                windowNameChanged = true;
            }
        });

        TestOnUIThread([&page]() {
            page->_RequestWindowRename(winrt::hstring{ L"Foo" });
        });
        TestOnUIThread([&]() {
            VERIFY_ARE_EQUAL(L"Foo", page->WindowProperties().WindowName());
            VERIFY_IS_TRUE(windowNameChanged,
                           L"The window name should have changed, and we should have raised a notification that WindowNameForDisplay changed");
        });
    }
    void TabTests::TestWindowRenameFailure()
    {
        BEGIN_TEST_METHOD_PROPERTIES()
            TEST_METHOD_PROPERTY(L"IsolationLevel", L"Method")
        END_TEST_METHOD_PROPERTIES()

        auto page = _commonSetup();
        auto windowNameChanged = false;

        page->PropertyChanged([&page, &windowNameChanged](auto&&, const winrt::WUX::Data::PropertyChangedEventArgs& args) mutable {
            if (args.PropertyName() == L"WindowNameForDisplay")
            {
                windowNameChanged = true;
            }
        });

        TestOnUIThread([&page]() {
            page->_RequestWindowRename(winrt::hstring{ L"Foo" });
        });
        TestOnUIThread([&]() {
            VERIFY_IS_FALSE(windowNameChanged,
                            L"The window name should not have changed, we should have rejected the change.");
        });
    }

    void TabTests::TestPreviewCommitScheme()
    {
        Log::Comment(L"Preview a color scheme. Make sure it's applied, then committed accordingly");

        auto page = _commonSetup();
        VERIFY_IS_NOT_NULL(page);

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff0c0c0c }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate previewing the SetColorScheme action");
            SetColorSchemeArgs args{ L"Vintage" };
            ActionAndArgs actionAndArgs{ ShortcutAction::SetColorScheme, args };
            page->_PreviewAction(actionAndArgs);
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed to the preview");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff000000 }, backgroundColor);

            // And we should have stored a function to revert the change.
            VERIFY_ARE_EQUAL(1u, page->_restorePreviewFuncs.size());
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate committing the SetColorScheme action");

            SetColorSchemeArgs args{ L"Vintage" };
            page->_EndPreview();
            page->_HandleSetColorScheme(nullptr, ActionEventArgs{ args });
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff000000 }, backgroundColor);

            // After preview there should be no more restore functions to execute.
            VERIFY_ARE_EQUAL(0u, page->_restorePreviewFuncs.size());
        });

        Log::Comment(L"Sleep to let events propagate");
        // If you don't do this, we will _sometimes_ crash as we're tearing down
        // the control from this test as we start the next one. We crash
        // somewhere in the CursorPositionChanged handler. It's annoying, but
        // this works.
        Sleep(250);
    }

    void TabTests::TestPreviewDismissScheme()
    {
        Log::Comment(L"Preview a color scheme. Make sure it's applied, then dismissed accordingly");

        auto page = _commonSetup();
        VERIFY_IS_NOT_NULL(page);

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff0c0c0c }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate previewing the SetColorScheme action");
            SetColorSchemeArgs args{ L"Vintage" };
            ActionAndArgs actionAndArgs{ ShortcutAction::SetColorScheme, args };
            page->_PreviewAction(actionAndArgs);
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed to the preview");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff000000 }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate dismissing the SetColorScheme action");
            page->_EndPreview();
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be the same as it originally was");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff0c0c0c }, backgroundColor);
        });
        Log::Comment(L"Sleep to let events propagate");
        Sleep(250);
    }

    void TabTests::TestPreviewSchemeWhilePreviewing()
    {
        Log::Comment(L"Preview a color scheme, then preview another scheme. ");

        Log::Comment(L"Preview a color scheme. Make sure it's applied, then committed accordingly");

        auto page = _commonSetup();
        VERIFY_IS_NOT_NULL(page);

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff0c0c0c }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate previewing the SetColorScheme action");
            SetColorSchemeArgs args{ L"Vintage" };
            page->_PreviewColorScheme(args);
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed to the preview");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff000000 }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Now, preview another scheme");
            SetColorSchemeArgs args{ L"One Half Light" };
            page->_PreviewColorScheme(args);
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed to the preview");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xffFAFAFA }, backgroundColor);
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Emulate committing the SetColorScheme action");

            SetColorSchemeArgs args{ L"One Half Light" };
            page->_EndPreview();
            page->_HandleSetColorScheme(nullptr, ActionEventArgs{ args });
        });

        TestOnUIThread([&page, this]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"Color should be changed");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xffFAFAFA }, backgroundColor);
        });
        Log::Comment(L"Sleep to let events propagate");
        Sleep(250);
    }

    void TabTests::TestClampSwitchToTab()
    {
        Log::Comment(L"Test that switching to a tab index higher than the number of tabs just clamps to the last tab.");

        auto page = _commonSetup();
        VERIFY_IS_NOT_NULL(page);

        Log::Comment(L"Create a second tab");
        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 1 };
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(2u, page->_tabs.Size());

        Log::Comment(L"Create a third tab");
        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 2 };
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(3u, page->_tabs.Size());

        TestOnUIThread([&page]() {
            auto focusedTabIndexOpt{ page->_GetFocusedTabIndex() };
            VERIFY_IS_TRUE(focusedTabIndexOpt.has_value());
            VERIFY_ARE_EQUAL(2u, focusedTabIndexOpt.value());
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Switch to the first tab");
            page->_SelectTab(0);
        });

        TestOnUIThread([&page]() {
            auto focusedTabIndexOpt{ page->_GetFocusedTabIndex() };

            VERIFY_IS_TRUE(focusedTabIndexOpt.has_value());
            VERIFY_ARE_EQUAL(0u, focusedTabIndexOpt.value());
        });

        TestOnUIThread([&page]() {
            Log::Comment(L"Switch to the tab 6, which is greater than number of tabs. This should switch to the third tab");
            page->_SelectTab(6);
        });

        TestOnUIThread([&page]() {
            auto focusedTabIndexOpt{ page->_GetFocusedTabIndex() };
            VERIFY_IS_TRUE(focusedTabIndexOpt.has_value());
            VERIFY_ARE_EQUAL(2u, focusedTabIndexOpt.value());
        });
    }

    void TabTests::TestNewTabArgsOverrideProfileSettings()
    {
        Log::Comment(L"GH#20749: Settings from NewTerminalArgs should not be "
                     L"replaced with the profile's settings when the tab is initialized.");

        auto page = _commonSetup();
        VERIFY_IS_NOT_NULL(page);

        TestOnUIThread([&page]() {
            NewTerminalArgs newTerminalArgs{ 0 };
            newTerminalArgs.ColorScheme(L"Vintage");
            page->_OpenNewTab(newTerminalArgs);
        });
        VERIFY_ARE_EQUAL(2u, page->_tabs.Size());

        TestOnUIThread([&page]() {
            const auto& activeControl{ page->_GetActiveControl() };
            VERIFY_IS_NOT_NULL(activeControl);

            Log::Comment(L"The new tab should use the scheme from the args, not the profile");
            const til::color backgroundColor{ activeControl.BackgroundColor() };
            VERIFY_ARE_EQUAL(til::color{ 0xff000000 }, backgroundColor);
        });
        Log::Comment(L"Sleep to let events propagate");
        Sleep(250);
    }
}
