//
//  app_cell.hpp
//  Moonlight
//
//  Created by Даниил Виноградов on 03.06.2021.
//

#pragma once

#include <borealis.hpp>
#include "GameStreamClient.hpp"

using namespace brls;

class AppCell : public Box {
  public:
    AppCell(const Host& host, const AppInfo& app, int currentApp,
            const std::string& currentAppName = "");

    BRLS_BIND(Image, image, "image");
    BRLS_BIND(Label, title, "title");
    BRLS_BIND(Image, currentAppImage, "current_app_image");
    BRLS_BIND(Image, favoriteAppImage, "favorite_app_image");
    BRLS_BIND(Rectangle, unactiveLayer, "unactive_layer");

    void setFavorite(bool favorite);

  private:
    void updateFavoriteAction(Host host, AppInfo app);
    void fetchBoxArt(const Host& host, int appId, int attempt);
    void retryBoxArt(const Host& host, int appId, int attempt);
};
