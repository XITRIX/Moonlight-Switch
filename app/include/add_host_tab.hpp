//
//  add_host_tab.hpp
//  Moonlight
//
//  Created by XITRIX on 26.05.2021.
//

#pragma once

#include <cstdint>
#include <borealis.hpp>
#include "Settings.hpp"
#include "GameStreamClient.hpp"

class AddHostTab : public brls::Box
{
  public:
    AddHostTab();
    ~AddHostTab() override;

    static brls::View* create();

    // Pairs with a new PIN and saves the host with the certificate it vouches for
    static void pairHost(const Host& host, const std::function<void()>& finished);

  private:
    void findHost();
    void stopSearchHost();
    void connectHost(const Host& host);
    void fillSearchBox(const GSResult<std::vector<Host>>& hostsRes);
    void appendSearchHosts(const std::vector<Host>& hosts);
    static void pauseSearching();
    static void startSearching();
    brls::Event<GSResult<std::vector<Host>>>::Subscription searchSubscription;
    uint64_t searchGeneration = 0;

    bool searchBoxIpExists(const std::string& ip);
    
    BRLS_BIND(brls::InputCell, hostIP, "hostIP");
    BRLS_BIND(brls::DetailCell, connect, "connect");
    BRLS_BIND(brls::Box, searchBox, "search_box");
    BRLS_BIND(brls::Box, loader, "loader");
    BRLS_BIND(brls::Header, searchHeader, "search_header");
};
