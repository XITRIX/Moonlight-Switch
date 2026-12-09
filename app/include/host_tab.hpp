//
//  host_tab.hpp
//  Moonlight
//
//  Created by XITRIX on 26.05.2021.
//

#pragma once

#include <Settings.hpp>
#include <borealis.hpp>
#include <cstdint>

enum HostState { FETCHING, AVAILABLE, UNAVAILABLE, CERT_CHANGED };

class HostTab : public brls::Box {
  public:
    HostTab(const Host& host);
    void reloadHost();

    void willAppear(bool resetState) override;
    void willDisappear(bool resetState) override;

    BRLS_BIND(brls::DetailCell, connect, "connect");
    BRLS_BIND(brls::DetailCell, pair, "pair");
    BRLS_BIND(brls::DetailCell, remove, "remove");
    BRLS_BIND(brls::Header, header, "header");

  private:
    void askToPairAgain(const std::string& message);
    void pairAgain();
    void pollHost();
    void showUnavailable();
    void wakeUpHost();

    Host host;
    HostState state = HostState::FETCHING;
    uint64_t wakeRequestGeneration = 0;

    brls::RepeatingTimer pollTimer;
    bool polling = false;
    uint64_t reloadGeneration = 0;
    bool openAppsWhenReady = false;
};
