#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

using namespace geode::prelude;

static float rnd(float a, float b) {
    static std::mt19937 gen{std::random_device{}()};
    return std::uniform_real_distribution<float>(a, b)(gen);
}

struct Drop { CCPoint pos, vel; float size, floor, life; };
struct Gib { CCSprite* sprite; CCPoint vel; float spin; };

class GoreNode : public CCNode {
public:
    CCDrawNode* m_stains;
    CCDrawNode* m_blood;
    CCDrawNode* m_wounds[2];
    std::vector<Drop> m_drops;
    std::vector<Gib> m_gibs;
    std::vector<CCRect> m_solids;
    CCPoint m_last[2], m_vel[2];
    ccColor4F m_color;
    float m_amount = 1.f, m_alive = 0.f, m_drip = 0.f;
    int m_woundCount = 0, m_stainCount = 0, m_pieces = 3;
    bool m_dead = false, m_bleed = true;

    static GoreNode* create() {
        auto ret = new GoreNode();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        auto mod = Mod::get();
        auto c = mod->getSettingValue<ccColor3B>("blood-color");
        m_color = {c.r / 255.f, c.g / 255.f, c.b / 255.f, 1.f};
        m_amount = mod->getSettingValue<int64_t>("blood-amount") / 100.f;
        m_pieces = static_cast<int>(mod->getSettingValue<int64_t>("pieces"));
        m_bleed = mod->getSettingValue<bool>("bleed-alive");

        m_stains = CCDrawNode::create();
        m_blood = CCDrawNode::create();
        this->addChild(m_stains, 0);
        this->addChild(m_blood, 2);
        for (auto& w : m_wounds) {
            w = CCDrawNode::create();
            this->addChild(w, 1);
        }
        this->scheduleUpdate();
        return true;
    }

    ccColor4F shade() {
        float k = rnd(0.6f, 1.1f);
        return {std::min(1.f, m_color.r * k), std::min(1.f, m_color.g * k), std::min(1.f, m_color.b * k), 1.f};
    }

    void stain(CCPoint p, float size, bool flat) {
        if (m_stainCount > 1800) return;
        auto col = shade();
        for (int i = 0; i < 4; i++) {
            CCPoint off = flat ? ccp(rnd(-size * 2, size * 2), rnd(-0.6f, 0.3f))
                               : ccp(rnd(-size, size), rnd(-size, size));
            m_stains->drawDot(p + off, size * rnd(0.35f, 0.8f), col);
        }
        m_stainCount++;
    }

    void addDrop(CCPoint pos, CCPoint vel, float size, float floor, float life) {
        if (m_drops.size() < 700) m_drops.push_back({pos, vel, size, floor, life});
    }

    void makeGibs(PlayerObject* player, CCPoint base) {
        auto icon = SimplePlayer::create(0);
        icon->updatePlayerFrame(GameManager::get()->getPlayerFrame(), IconType::Cube);
        icon->setColors(player->m_playerColor1, player->m_playerColor2);
        icon->updateColors();
        icon->setPosition({16.f, 16.f});

        auto rt = CCRenderTexture::create(32, 32);
        rt->begin();
        icon->visit();
        rt->end();
        auto tex = rt->getSprite()->getTexture();

        float s = 32.f / m_pieces;
        for (int row = 0; row < m_pieces; row++) {
            for (int col = 0; col < m_pieces; col++) {
                auto piece = CCSprite::createWithTexture(tex, CCRect{col * s, row * s, s, s});
                piece->setFlipY(true);
                CCPoint off = ccp((col + 0.5f) * s - 16.f, (row + 0.5f) * s - 16.f);
                piece->setPosition(player->getPosition() + off);
                piece->setScale(player->getScale());
                this->addChild(piece, 3);
                CCPoint vel = base * 0.4f + off * rnd(6.f, 14.f) + ccp(rnd(-60, 60), rnd(60, 260));
                m_gibs.push_back({piece, vel, rnd(-720, 720)});
            }
        }
    }

    void collectSolids(CCArray* objects, CCPoint center) {
        m_solids.clear();
        if (!objects) return;
        for (auto obj : CCArrayExt<GameObject*>(objects)) {
            auto type = obj->m_objectType;
            if (type != GameObjectType::Solid && type != GameObjectType::Hazard &&
                type != GameObjectType::AnimatedHazard) continue;
            auto p = obj->getPosition();
            if (std::abs(p.x - center.x) > 450 || std::abs(p.y - center.y) > 300) continue;
            m_solids.push_back(obj->getObjectRect());
        }
    }

    void kill(PlayerObject* player, int index) {
        CCPoint pos = player->getPosition();
        CCPoint base = m_vel[index];
        int count = static_cast<int>(140 * m_amount);
        for (int i = 0; i < count; i++) {
            float a = rnd(0.f, 6.2831f);
            float speed = rnd(40.f, 330.f);
            CCPoint vel = base * rnd(0.1f, 0.8f) + ccp(std::cos(a) * speed, std::sin(a) * speed + 90);
            addDrop(pos, vel, rnd(0.8f, 3.2f), 90.f, 4.f);
        }
        makeGibs(player, base);
    }

    void trackPlayer(PlayerObject* player, int i, float dt) {
        auto wound = m_wounds[i];
        if (!player || !player->isVisible() || m_dead) {
            wound->setVisible(false);
            return;
        }
        CCPoint pos = player->getPosition();
        CCPoint v = (pos - m_last[i]) / dt;
        m_vel[i] = (std::abs(v.x) < 900 && std::abs(v.y) < 900) ? v : CCPointZero;
        m_last[i] = pos;
        wound->setVisible(m_bleed);
        wound->setPosition(pos);
        wound->setRotation(player->getRotation());
        wound->setScale(player->getScale());
    }

    void addWound() {
        m_woundCount++;
        for (auto w : m_wounds) {
            CCPoint p = ccp(rnd(-10, 10), rnd(-10, 10));
            for (int i = 0; i < 5; i++) {
                w->drawDot(p + ccp(rnd(-3, 3), rnd(-3, 3)), rnd(0.8f, 2.2f), shade());
            }
            w->drawSegment(p, p + ccp(rnd(-2, 2), -rnd(3, 8)), 0.7f, m_color);
        }
    }

    void bleed(PlayerObject* player, float dt) {
        if (!player || !player->isVisible()) return;
        CCPoint pos = player->getPosition();
        float floor = (player->m_isOnGround && !player->m_isUpsideDown) ? pos.y - 15.f * player->getScale() : 90.f;
        CCPoint vel = ccp(rnd(-30, 30), rnd(-20, 40));
        addDrop(pos + ccp(rnd(-12, 4), rnd(-12, 0)), vel, rnd(0.8f, 2.f), floor, 1.5f);
    }

    void update(float dt) override {
        auto pl = PlayLayer::get();
        if (!pl || pl->m_isPaused || dt <= 0.f) return;
        dt = std::min(dt, 1.f / 30.f);
        bool dual = pl->m_gameState.m_isDualMode;
        trackPlayer(pl->m_player1, 0, dt);
        trackPlayer(dual ? pl->m_player2 : nullptr, 1, dt);

        if (!m_dead && m_bleed) {
            m_alive += dt;
            if (m_woundCount < 8 && m_alive > 2.5f * (m_woundCount + 1)) addWound();
            m_drip += dt * m_amount * (4 + m_woundCount * 3);
            while (m_drip >= 1.f) {
                m_drip -= 1.f;
                bleed(pl->m_player1, dt);
                if (dual) bleed(pl->m_player2, dt);
            }
        }

        m_blood->clear();
        for (size_t i = 0; i < m_drops.size();) {
            auto& d = m_drops[i];
            CCPoint old = d.pos;
            d.vel.y -= 900.f * dt;
            d.pos = d.pos + d.vel * dt;
            d.life -= dt;
            bool hit = false;
            if (m_dead) {
                for (auto const& r : m_solids) {
                    if (!r.containsPoint(d.pos) || r.containsPoint(old)) continue;
                    bool top = old.y >= r.getMaxY();
                    if (top) d.pos.y = r.getMaxY();
                    stain(d.pos, d.size, top);
                    hit = true;
                    break;
                }
            }
            if (!hit && d.vel.y < 0 && old.y >= d.floor && d.pos.y <= d.floor) {
                d.pos.y = d.floor;
                stain(d.pos, d.size, true);
                hit = true;
            }
            if (hit || d.life <= 0) {
                d = m_drops.back();
                m_drops.pop_back();
                continue;
            }
            m_blood->drawSegment(d.pos, d.pos - d.vel * 0.012f, d.size * 0.7f, m_color);
            i++;
        }

        for (auto& g : m_gibs) {
            CCPoint pos = g.sprite->getPosition();
            g.vel.y -= 900.f * dt;
            pos = pos + g.vel * dt;
            float floor = 90.f + 16.f / m_pieces;
            for (auto const& r : m_solids) {
                if (r.containsPoint(pos) && g.vel.y < 0) floor = std::max(floor, r.getMaxY() + 16.f / m_pieces);
            }
            if (pos.y < floor && g.vel.y < 0) {
                pos.y = floor;
                if (g.vel.y < -80) stain(pos - ccp(0, 16.f / m_pieces), 3.f, true);
                g.vel = ccp(g.vel.x * 0.6f, -g.vel.y * 0.35f);
                g.spin *= 0.5f;
            }
            g.sprite->setPosition(pos);
            g.sprite->setRotation(g.sprite->getRotation() + g.spin * dt);
            if (rnd(0, 1) < 0.15f * m_amount && std::abs(g.vel.x) > 20) {
                addDrop(pos, g.vel * 0.2f, rnd(0.7f, 1.6f), 90.f, 1.f);
            }
        }
    }

    void reset(bool keepStains) {
        for (auto& g : m_gibs) g.sprite->removeFromParent();
        m_gibs.clear();
        m_drops.clear();
        m_solids.clear();
        m_blood->clear();
        for (auto w : m_wounds) w->clear();
        if (!keepStains) {
            m_stains->clear();
            m_stainCount = 0;
        }
        m_alive = m_drip = 0.f;
        m_woundCount = 0;
        m_dead = false;
        m_vel[0] = m_vel[1] = CCPointZero;
    }
};

class ScreenSplat : public CCNode {
public:
    struct Blob { CCPoint pos; float radius; };
    CCDrawNode* m_draw;
    std::vector<Blob> m_blobs;
    ccColor3B m_color;
    float m_time = 0.f;

    static ScreenSplat* create() {
        auto ret = new ScreenSplat();
        if (ret->init()) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    bool init() override {
        if (!CCNode::init()) return false;
        m_color = Mod::get()->getSettingValue<ccColor3B>("blood-color");
        m_draw = CCDrawNode::create();
        m_draw->setBlendFunc({GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA});
        this->addChild(m_draw);
        this->scheduleUpdate();
        return true;
    }

    void splat() {
        auto win = CCDirector::get()->getWinSize();
        m_blobs.clear();
        for (int s = 0; s < 6; s++) {
            CCPoint c = ccp(rnd(0, 1) < 0.5f ? rnd(0, 70) : win.width - rnd(0, 70), rnd(0, win.height));
            m_blobs.push_back({c, rnd(10, 22)});
            for (int i = 0; i < 10; i++) {
                m_blobs.push_back({c + ccp(rnd(-35, 35), rnd(-35, 35)), rnd(1.5f, 6.f)});
            }
        }
        m_time = 1.5f;
    }

    void clear() {
        m_time = 0.f;
        m_draw->clear();
    }

    void update(float dt) override {
        if (m_time <= 0.f) return;
        m_time -= dt;
        m_draw->clear();
        if (m_time <= 0.f) return;
        float a = std::min(0.75f, m_time);
        ccColor4F col = {m_color.r / 255.f, m_color.g / 255.f, m_color.b / 255.f, a};
        for (auto const& b : m_blobs) m_draw->drawDot(b.pos, b.radius, col);
    }
};

class $modify(GorePlayLayer, PlayLayer) {
    struct Fields {
        GoreNode* gore = nullptr;
        ScreenSplat* screen = nullptr;
        bool slowed = false;
    };

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        if (!Mod::get()->getSettingValue<bool>("enabled")) return true;
        m_fields->gore = GoreNode::create();
        m_objectLayer->addChild(m_fields->gore, 1000);
        if (Mod::get()->getSettingValue<bool>("screen-blood")) {
            m_fields->screen = ScreenSplat::create();
            this->addChild(m_fields->screen, 1000);
        }
        return true;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = player && player->m_isDead;
        PlayLayer::destroyPlayer(player, object);
        auto gore = m_fields->gore;
        if (!gore || gore->m_dead || !player || wasDead || !player->m_isDead) return;

        gore->m_dead = true;
        gore->collectSolids(m_objects, player->getPosition());
        gore->kill(player, player == m_player2 ? 1 : 0);
        if (m_gameState.m_isDualMode) {
            auto other = player == m_player1 ? m_player2 : m_player1;
            if (other) gore->kill(other, other == m_player2 ? 1 : 0);
        }
        if (m_fields->screen) m_fields->screen->splat();
        if (Mod::get()->getSettingValue<bool>("sound")) {
            FMODAudioEngine::sharedEngine()->playEffect("squish.ogg"_spr);
        }
        if (Mod::get()->getSettingValue<bool>("slow-mo")) {
            CCDirector::get()->getScheduler()->setTimeScale(0.5f);
            m_fields->slowed = true;
        }
    }

    void restoreSpeed() {
        if (!m_fields->slowed) return;
        CCDirector::get()->getScheduler()->setTimeScale(1.f);
        m_fields->slowed = false;
    }

    void resetLevel() {
        this->restoreSpeed();
        PlayLayer::resetLevel();
        if (m_fields->gore) m_fields->gore->reset(Mod::get()->getSettingValue<bool>("keep-stains"));
        if (m_fields->screen) m_fields->screen->clear();
    }

    void onQuit() {
        this->restoreSpeed();
        PlayLayer::onQuit();
    }
};
