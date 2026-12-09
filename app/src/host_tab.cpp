//
//  host_tab.cpp
//  Moonlight
//
//  Created by XITRIX on 26.05.2021.
//

#include "host_tab.hpp"
#include "GameStreamClient.hpp"
#include "add_host_tab.hpp"
#include "app_list_view.hpp"
#include "helper.hpp"
#include "main_tabs_view.hpp"

using namespace brls::literals;

namespace {
constexpr brls::Time HOST_POLL_INTERVAL_MS = 10000;

std::string host_subtitle(const Host& host) {
    std::string subtitle = host.address;
    if (!host.remoteAddress.empty() && host.remoteAddress != host.address) {
        subtitle = subtitle.empty() ? host.remoteAddress
                                    : subtitle + " | " + host.remoteAddress;
    }
    return subtitle;
}
}

HostTab::HostTab(const Host& host) : host(host) {
    // Inflate the tab from the XML file
    this->inflateFromXMLRes("xml/tabs/host.xml");

    pair->setText("host/pair_again"_i18n);
    pair->setVisibility(brls::Visibility::GONE);
    pair->registerClickAction([this](View* view) {
        askToPairAgain(state == CERT_CHANGED ? "host/cert_changed"_i18n
                                             : "host/unverified"_i18n);
        return true;
    });

    remove->setText("common/remove"_i18n);
    remove->title->setTextColor(RGB(229, 57, 53));

    pollTimer.setCallback([this] { pollHost(); });

    reloadHost();

    registerAction("host/rename"_i18n, ControllerButton::BUTTON_START,
                   [this](View* view) {
                       std::string title = this->host.hostname;
                       Application::getPlatform()->getImeManager()->openForText(
                               [this](const std::string& text) {
                                   this->host.hostname = text;
                                   Settings::instance().add_host(this->host);
                                   MainTabs::getInstanse()->refillTabs();
                               },
                               "host/rename_title"_i18n, "", 60, title, 0);

                       return true;
                   });

    connect->registerClickAction([this](View* view) {
        switch (state) {
        case AVAILABLE:
            this->present(new AppListView(this->host));
            break;
        case UNAVAILABLE:
            if (GameStreamClient::can_wake_up_host(this->host)) {
                const auto wakeRequestId = ++this->wakeRequestGeneration;
                this->canceledWakeRequestGeneration = 0;

                Dialog* loader =
                    createLoadingDialog("host/wake_up_message"_i18n,
                                        [this, wakeRequestId] {
                                            if (this->wakeRequestGeneration ==
                                                wakeRequestId) {
                                                this->canceledWakeRequestGeneration =
                                                    wakeRequestId;
                                            }
                                        });
                loader->open();

                ASYNC_RETAIN
                GameStreamClient::wake_up_host(
                    this->host,
                    [ASYNC_TOKEN, loader, wakeRequestId](
                        const GSResult<bool>& result) {
                        ASYNC_RELEASE

                        if (wakeRequestId != this->wakeRequestGeneration) {
                            return;
                        }

                        if (this->canceledWakeRequestGeneration ==
                            wakeRequestId) {
                            return;
                        }

                        loader->close([this, result, wakeRequestId] {
                            if (wakeRequestId != this->wakeRequestGeneration) {
                                return;
                            }

                            if (result.isSuccess() ||
                                result.code() == GS_CERT_MISMATCH) {
                                reloadHost();
                            } else {
                                showError("host/wake_up_error"_i18n);
                            }
                        });
                    });
            }
            break;
        case CERT_CHANGED:
            askToPairAgain("host/cert_changed"_i18n);
            break;
        case FETCHING:
            break;
        }
        return true;
    });

    remove->registerClickAction([host](View* view) {
        auto* dialog = new Dialog("host/remove_message"_i18n);
        dialog->addButton("common/cancel"_i18n, [] {});
        dialog->addButton("common/remove"_i18n, [host] {
            Settings::instance().remove_host(host);
            MainTabs::getInstanse()->refillTabs();
        });
        dialog->open();

        return true;
    });
}

void HostTab::willAppear(bool resetState) {
    Box::willAppear(resetState);
    pollTimer.start(HOST_POLL_INTERVAL_MS);
}

void HostTab::willDisappear(bool resetState) {
    Box::willDisappear(resetState);
    pollTimer.stop();
}

void HostTab::reloadHost() {
    reloadGeneration++;
    state = FETCHING;
    header->setTitle("host/status"_i18n + ": " + "host/fetching"_i18n);
    header->setSubtitle(host_subtitle(host));
    connect->setText("host/wait"_i18n);
    pair->setVisibility(brls::Visibility::GONE);

    ASYNC_RETAIN
    GameStreamClient::instance().connect(
        host, [ASYNC_TOKEN](const GSResult<SERVER_DATA>& result) {
            ASYNC_RELEASE

            if (result.isSuccess()) {
                const auto connectedAddress =
                    GameStreamClient::instance().active_address(this->host);
                header->setTitle("host/status"_i18n + ": " + "host/ready"_i18n);
                header->setSubtitle(connectedAddress.empty()
                                        ? host_subtitle(this->host)
                                        : connectedAddress);
                connect->setText("host/connect"_i18n);
                state = AVAILABLE;

                // Paired before certificates were saved, so not pinned
                if (this->host.serverCert.empty() && result.value().paired)
                    pair->setVisibility(brls::Visibility::VISIBLE);
            } else if (result.code() == GS_CERT_MISMATCH) {
                header->setTitle("host/status"_i18n + ": " +
                                 "host/unable"_i18n);
                connect->setText("host/connect"_i18n);
                pair->setVisibility(brls::Visibility::VISIBLE);
                state = CERT_CHANGED;
            } else {
                showUnavailable();
            }
        });
}

void HostTab::showUnavailable() {
    header->setTitle("host/status"_i18n + ": " + "host/unable"_i18n);
    header->setSubtitle(host_subtitle(host));
    connect->setText("host/wake_up"_i18n);
    pair->setVisibility(brls::Visibility::GONE);
    state = UNAVAILABLE;
}

void HostTab::pollHost() {
    if (polling || state == FETCHING)
        return;

    auto activities = Application::getActivitiesStack();
    if (activities.empty() || activities.back() != getParentActivity())
        return;

    polling = true;
    const auto generation = reloadGeneration;

    ASYNC_RETAIN
    GameStreamClient::instance().check_online(
        host, [ASYNC_TOKEN, generation](const GSResult<bool>& result) {
            ASYNC_RELEASE

            polling = false;
            if (generation != reloadGeneration || state == FETCHING)
                return;

            const bool online = result.isSuccess() && result.value();
            if (online && state == UNAVAILABLE) {
                reloadHost();
            } else if (!online && state == AVAILABLE) {
                showUnavailable();
            }
        });
}

void HostTab::askToPairAgain(const std::string& message) {
    auto* dialog = new Dialog(message);
    dialog->addButton("common/cancel"_i18n, [] {});
    dialog->addButton("host/pair_again"_i18n, [this] { pairAgain(); });
    dialog->open();
}

void HostTab::pairAgain() {
    Dialog* loader = createLoadingDialog("add_host/try_connect"_i18n);
    loader->open();

    // The saved certificate is what is being replaced, so don't pin to it
    Host unpinned = host;
    unpinned.serverCert.clear();

    ASYNC_RETAIN
    GameStreamClient::instance().connect(
        unpinned, [ASYNC_TOKEN, loader](const GSResult<SERVER_DATA>& result) {
            ASYNC_RELEASE

            loader->close([this, result] {
                if (result.isSuccess()) {
                    AddHostTab::pairHost(host, [] {});
                } else {
                    showError(result.error());
                }
            });
        });
}
