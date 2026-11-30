#pragma once

#include <Potato/Game.h>

class Gameplay final : public potato::Game
{
public:
    bool init(const potato::GameContext& context) override;
    void buildDefaultScene(const potato::GameContext& context) override;
    void fixedUpdate(const potato::GameContext& context, float dt) override;
};
