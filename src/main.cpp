#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <unordered_set>
#include <vector>

using namespace geode::prelude;

static float rnd(float a, float b) {
    static std::mt19937 gen{std::random_device{}()};
    return std::uniform_real_distribution<float>(a, b)(gen);
}
static bool isHazard(GameObject* o) {
    return o && (o->m_objectType == GameObjectType::Hazard || o->m_objectType == GameObjectType::AnimatedHazard);
}
static bool isVehicle(PlayerObject* p) {
    return p->m_isShip || p->m_isBird || p->m_isBall || p->m_isDart || p->m_isRobot || p->m_isSpider || p->m_isSwing;
}
static void fit(CCSprite* s, float width) { s->setScale(width / s->getContentSize().width); }
static CCPoint turn(CCPoint p, float degrees) {
    float a = -degrees * 0.0174533f;
    return ccp(p.x * std::cos(a) - p.y * std::sin(a), p.x * std::sin(a) + p.y * std::cos(a));
}
static ccColor3B tint3(ccColor4F c) {
    return {static_cast<GLubyte>(c.r * 255), static_cast<GLubyte>(c.g * 255), static_cast<GLubyte>(c.b * 255)};
}
template <class T> static T setting(char const* key) { return Mod::get()->getSettingValue<T>(key); }

enum class Kind { Blood, Spark, Smoke, Fire, Debris };
struct Particle { CCPoint pos, vel; float size, life, max, grav; Kind kind; ccColor4F color; CCSprite* s; };
struct Rope { int owner; CCPoint local; std::vector<CCPoint> at, old; std::vector<CCSprite*> parts; CCSprite* tip; };
struct Piece { CCSprite* sprite; CCPoint vel; float spin, age; bool stuck, crashes, gone; };

class GoreNode : public CCNode {
public:
    CCSpriteBatchNode *m_stains, *m_fx;
    CCNode* m_wounds[2];
    std::vector<Rope> m_ropes;
    std::unordered_set<GameObject*> m_struck;
    int m_hits[2] = {0, 0};
    float m_iframes[2] = {0, 0};
    CCLayerColor *m_wash = nullptr, *m_edges[2] = {nullptr, nullptr};
    std::vector<Particle> m_parts;
    std::vector<Piece> m_pieces;
    std::vector<CCRect> m_solids;
    std::vector<std::pair<float, GameObject*>> m_hazards;
    std::unordered_set<GameObject*> m_grazed;
    CCPoint m_last[2], m_vel[2];
    int m_stainCount = 0;
    float m_drip[2] = {0, 0}, m_cool[2] = {0, 0}, m_time = 0, m_since = 0, m_wait = 2, m_amount = 1;
    bool m_dead = false, m_pending = false, m_built = false;
    ccColor4F m_blood;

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
        auto c = setting<ccColor3B>("blood-color");
        m_blood = {c.r / 255.f, c.g / 255.f, c.b / 255.f, 1.f};
        m_amount = setting<int64_t>("blood-amount") / 100.f;
        m_stains = CCSpriteBatchNode::create("drop.png"_spr, 600);
        m_fx = CCSpriteBatchNode::create("drop.png"_spr, 600);
        this->addChild(m_stains, 0);
        this->addChild(m_fx, 4);
        for (auto& w : m_wounds) {
            w = CCNode::create();
            this->addChild(w, 1);
        }
        this->scheduleUpdate();
        return true;
    }

    void addScreen(CCNode* parent) {
        if (!setting<bool>("screen-fx")) return;
        auto win = CCDirector::get()->getWinSize();
        m_wash = CCLayerColor::create({95, 100, 110, 0}, win.width, win.height);
        parent->addChild(m_wash, 1000);
        for (int i = 0; i < 2; i++) {
            m_edges[i] = CCLayerColor::create({150, 0, 0, 0}, win.width, 14.f);
            m_edges[i]->setPosition({0.f, i ? win.height - 14.f : 0.f});
            parent->addChild(m_edges[i], 1001);
        }
    }

    void emit(Kind kind, CCPoint pos, CCPoint vel, float size, float life, ccColor4F color) {
        if (m_parts.size() >= 550) return;
        auto s = CCSprite::createWithTexture(m_fx->getTexture());
        s->setColor(tint3(color));
        s->setPosition(pos);
        m_fx->addChild(s);
        float grav = kind == Kind::Smoke || kind == Kind::Fire ? 60.f : -800.f;
        m_parts.push_back({pos, vel, size, life, life, grav, kind, color, s});
    }

    void spray(Kind kind, CCPoint pos, CCPoint base, int count, float speed, float size, float life, ccColor4F color) {
        for (int i = 0; i < count; i++) {
            float a = rnd(0.f, 6.2831f), s = rnd(speed * 0.2f, speed);
            emit(kind, pos, base + ccp(std::cos(a) * s, std::sin(a) * s), size * rnd(0.5f, 1.4f),
                 life * rnd(0.6f, 1.2f), color);
        }
    }

    void bloodBurst(CCPoint pos, CCPoint base, int count, float speed) {
        spray(Kind::Blood, pos, base, static_cast<int>(count * m_amount), speed, 1.6f, 3.f, m_blood);
    }

    CCSprite* snapshot(PlayerObject* p, int frame, IconType type, CCRect rect) {
        auto icon = SimplePlayer::create(0);
        icon->updatePlayerFrame(frame, type);
        icon->setColors(p->m_playerColor1, p->m_playerColor2);
        icon->updateColors();
        icon->setPosition({32.f, 32.f});
        auto rt = CCRenderTexture::create(64, 64);
        rt->begin();
        icon->visit();
        rt->end();
        auto sprite = CCSprite::createWithTexture(rt->getSprite()->getTexture(), rect);
        sprite->setFlipY(true);
        return sprite;
    }

    void addPiece(CCSprite* s, CCPoint pos, CCPoint vel, float spin, bool stuck, bool crashes) {
        s->setPosition(pos);
        this->addChild(s, 3);
        m_pieces.push_back({s, vel, spin, 0.f, stuck, crashes, false});
    }

    void cubeGibs(PlayerObject* p, CCPoint base) {
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                auto s = snapshot(p, GameManager::get()->getPlayerFrame(), IconType::Cube,
                                  {17.f + col * 10.f, 17.f + row * 10.f, 10.f, 10.f});
                CCPoint off = ccp((col - 1) * 10.f, (row - 1) * 10.f);
                s->setScale(p->getScale());
                addPiece(s, p->getPosition() + off, base * 0.3f + off * rnd(8.f, 16.f) + ccp(rnd(-60, 60), rnd(80, 260)),
                         rnd(-700, 700), false, false);
            }
        }
    }

    void collectSolids(CCArray* objects, CCPoint center) {
        m_solids.clear();
        for (auto o : CCArrayExt<GameObject*>(objects)) {
            if (o->m_objectType != GameObjectType::Solid && !isHazard(o)) continue;
            auto at = o->getPosition();
            if (std::abs(at.x - center.x) > 450 || std::abs(at.y - center.y) > 300) continue;
            m_solids.push_back(o->getObjectRect());
        }
    }

    void kill(PlayerObject* p, GameObject* killer, int i) {
        CCPoint pos = p->getPosition(), vel = m_vel[i];
        auto gm = GameManager::get();
        CCRect whole = {0.f, 0.f, 64.f, 64.f};
        bool spike = isHazard(killer) && killer->getObjectRect().size.width < 40.f &&
                     killer->getObjectRect().size.height < 40.f;
        CCPoint stick = pos;
        if (spike) {
            auto r = killer->getObjectRect();
            stick = pos + (ccp(r.getMidX(), r.getMidY()) - pos) * 0.4f;
        }
        bool stab = spike && setting<bool>("impale");
        m_wounds[i]->removeAllChildren();
        gutBurst(pos, vel, i);

        if (p->m_isShip || p->m_isBird) {
            m_wait = std::max(m_wait, static_cast<float>(setting<double>("crash-respawn-time")));
            auto pilot = snapshot(p, gm->getPlayerFrame(), IconType::Cube, whole);
            pilot->setScale(p->getScale() * 0.65f);
            pilot->setColor({170, 110, 110});
            pilot->setRotation(rnd(-30, 30));
            addPiece(pilot, stab ? stick : pos + ccp(0, 8), stab ? CCPointZero : ccp(vel.x * 0.4f, 240.f),
                     stab ? 0.f : 500.f, stab, false);
            auto ship = p->m_isShip ? snapshot(p, gm->getPlayerShip(), IconType::Ship, whole)
                                    : snapshot(p, gm->getPlayerBird(), IconType::Ufo, whole);
            ship->setScale(p->getScale());
            addPiece(ship, pos, ccp(std::max(90.f, vel.x * 0.6f), 170.f), 260.f, false, true);
            bloodBurst(stick, ccp(40, 0), 90, 220);
        } else if (isVehicle(p)) {
            explode(pos, vel * 0.3f);
            bloodBurst(pos, vel * 0.3f, 50, 220);
        } else if (stab && rnd(0, 100) >= setting<int64_t>("explode-chance")) {
            auto body = snapshot(p, gm->getPlayerFrame(), IconType::Cube, whole);
            body->setScale(p->getScale());
            body->setColor({180, 120, 120});
            body->setRotation(p->getRotation());
            addPiece(body, stick, CCPointZero, 0.f, true, false);
            bloodBurst(stick, ccp(30, 40), 110, 230);
        } else {
            cubeGibs(p, vel);
            bloodBurst(pos, vel * 0.25f, 170, 320);
        }
    }

    void explode(CCPoint at, CCPoint base) {
        spray(Kind::Fire, at, CCPointZero, 1, 1.f, 16.f, 0.2f, {1.f, 1.f, 0.9f, 1.f});
        spray(Kind::Fire, at, CCPointZero, 30, 110.f, 6.f, 0.5f, {1.f, 0.55f, 0.1f, 1.f});
        spray(Kind::Smoke, at, CCPointZero, 22, 60.f, 7.f, 1.4f, {0.18f, 0.15f, 0.14f, 1.f});
        spray(Kind::Debris, at, base, 45, 300.f, 1.8f, 4.f, {0.75f, 0.75f, 0.7f, 1.f});
        if (setting<bool>("sound")) FMODAudioEngine::sharedEngine()->playEffect("boom.ogg"_spr);
    }

    CCSprite* art(char const* name, float width, CCNode* parent, CCPoint pos, int z = 0) {
        auto s = CCSprite::create(name);
        fit(s, width);
        s->setPosition(pos);
        parent->addChild(s, z);
        return s;
    }

    void addRope(PlayerObject* p, int i, CCPoint local, int links, char const* tip, float tipSize) {
        Rope r;
        r.owner = i;
        r.local = local;
        r.tip = nullptr;
        CCPoint at = p->getPosition() + turn(local, p->getRotation());
        for (int n = 0; n <= links; n++) r.at.push_back(at - ccp(n * 0.5f, n * 2.f));
        r.old = r.at;
        for (int n = 0; n < links; n++) {
            r.parts.push_back(art("gut.png"_spr, 7.f, this, at, 2));
            if (tip) r.parts.back()->setScaleY(r.parts.back()->getScaleY() * 0.45f);
        }
        if (tip) r.tip = art(tip, tipSize, this, at, 3);
        m_ropes.push_back(r);
    }

    void updateRopes(PlayLayer* pl, float dt) {
        for (auto& r : m_ropes) {
            auto p = r.owner ? pl->m_player2 : pl->m_player1;
            bool shown = p->isVisible();
            for (auto s : r.parts) s->setVisible(shown);
            if (r.tip) r.tip->setVisible(shown);
            r.at[0] = p->getPosition() + turn(r.local * p->getScale(), p->getRotation());
            for (size_t n = 1; n < r.at.size(); n++) {
                CCPoint now = r.at[n];
                r.at[n] = now + (now - r.old[n]) * 0.93f + ccp(0, -700 * dt * dt);
                r.old[n] = now;
                CCPoint d = r.at[n] - r.at[n - 1];
                float len = std::sqrt(d.x * d.x + d.y * d.y);
                if (len > 3.8f) r.at[n] = r.at[n - 1] + d * (3.8f / len);
                auto s = r.parts[n - 1];
                d = r.at[n] - r.at[n - 1];
                s->setPosition((r.at[n] + r.at[n - 1]) * 0.5f);
                s->setRotation(-std::atan2(d.y, d.x) * 57.2958f);
            }
            if (r.tip) r.tip->setPosition(r.at.back());
        }
    }

    void cut(PlayerObject* p, CCPoint hazard, int i, float size) {
        CCPoint d = hazard - p->getPosition();
        float len = std::max(1.f, std::sqrt(d.x * d.x + d.y * d.y));
        CCPoint local = turn(d * (7.f / len), -p->getRotation()) + ccp(rnd(-4, 4), rnd(-4, 4));
        art("gash.png"_spr, size, m_wounds[i], local)->setRotation(rnd(0, 360));
        bloodBurst(p->getPosition() + turn(local, p->getRotation()), d * -5.f, static_cast<int>(size * 3), 140);
    }

    void hit(PlayerObject* p, GameObject* hazard, int i) {
        int stage = m_hits[i]++ % 6;
        m_iframes[i] = 0.35f;
        m_struck.insert(hazard);
        CCPoint pos = p->getPosition();
        auto rect = hazard->getObjectRect();
        cut(p, ccp(rect.getMidX(), rect.getMidY()), i, rnd(14, 19));
        if (isVehicle(p)) {
            art("panel.png"_spr, rnd(8, 12), m_wounds[i], ccp(rnd(-12, 12), rnd(-13, -7)), -1);
            spray(Kind::Debris, pos, ccp(-60, 40), 10, 150.f, 1.4f, 2.f, {0.7f, 0.74f, 0.8f, 1.f});
        }
        if (stage == 0) addRope(p, i, ccp(rnd(2, 8), rnd(1, 6)), 3, "eye.png"_spr, 7.f);
        if (stage == 1 || stage == 4) addRope(p, i, ccp(rnd(-8, 8), -9), 9, nullptr, 0);
        if (stage == 2) {
            auto liver = art("liver.png"_spr, 13.f, this, pos, 3);
            m_pieces.push_back({liver, ccp(rnd(-90, -20), rnd(90, 200)), rnd(-300, 300), 0.f, false, false, false});
        }
        if (stage == 3) addRope(p, i, ccp(rnd(-6, 2), -6), 4, "heart.png"_spr, 10.f);
        if (stage == 5) art("bone.png"_spr, 14.f, m_wounds[i], ccp(rnd(-8, 8), rnd(8, 12)), 1)->setRotation(rnd(-60, 60));
        if (setting<bool>("sound")) FMODAudioEngine::sharedEngine()->playEffect("squish.ogg"_spr);
    }

    void gutBurst(CCPoint pos, CCPoint base, int i) {
        auto throwOut = [&](CCSprite* s, CCPoint from) {
            m_pieces.push_back({s, base * 0.3f + ccp(rnd(-140, 140), rnd(60, 300)), rnd(-500, 500), 0.f, false, false, false});
            s->setPosition(from);
        };
        for (auto it = m_ropes.begin(); it != m_ropes.end();) {
            if (it->owner != i) { ++it; continue; }
            for (auto s : it->parts) throwOut(s, s->getPosition());
            if (it->tip) throwOut(it->tip, it->tip->getPosition());
            it = m_ropes.erase(it);
        }
        throwOut(art("heart.png"_spr, 10.f, this, pos, 3), pos);
        throwOut(art("liver.png"_spr, 13.f, this, pos, 3), pos);
        throwOut(art("eye.png"_spr, 7.f, this, pos, 3), pos);
        for (int n = 0; n < 8; n++) throwOut(art("gut.png"_spr, rnd(7, 11), this, pos, 3), pos);
        for (int n = 0; n < 3; n++) throwOut(art("bone.png"_spr, rnd(8, 12), this, pos, 3), pos);
        bloodBurst(pos, base * 0.2f, 220, 300);
    }

    void buildHazards(PlayLayer* pl) {
        m_built = true;
        for (auto o : CCArrayExt<GameObject*>(pl->m_objects)) {
            if (isHazard(o)) m_hazards.push_back({o->getPositionX(), o});
        }
        std::sort(m_hazards.begin(), m_hazards.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
    }

    void track(PlayerObject* p, int i, float dt) {
        auto wound = m_wounds[i];
        if (!p || !p->isVisible() || m_dead) {
            wound->setVisible(false);
            return;
        }
        CCPoint pos = p->getPosition();
        CCPoint v = (pos - m_last[i]) / dt;
        m_vel[i] = std::abs(v.x) < 900 && std::abs(v.y) < 900 ? v : CCPointZero;
        m_last[i] = pos;
        wound->setVisible(true);
        wound->setPosition(pos);
        wound->setRotation(p->getRotation());
        wound->setScale(p->getScale());

        m_cool[i] -= dt;
        m_iframes[i] -= dt;
        if (setting<bool>("graze-cuts") && m_cool[i] <= 0) {
            CCRect box = p->getObjectRect();
            box = CCRect{box.origin.x - 8, box.origin.y - 8, box.size.width + 16, box.size.height + 16};
            auto it = std::lower_bound(m_hazards.begin(), m_hazards.end(), pos.x - 300,
                                       [](auto const& a, float x) { return a.first < x; });
            for (; it != m_hazards.end() && it->first < pos.x + 300; ++it) {
                auto o = it->second;
                CCRect r = o->getObjectRect();
                if (!box.intersectsRect(r) || m_grazed.count(o)) continue;
                m_grazed.insert(o);
                m_cool[i] = 0.4f;
                cut(p, ccp(r.getMidX(), r.getMidY()), i, 9.f);
                break;
            }
        }
        // only a wounded player drips
        m_drip[i] += dt * m_hits[i] * 5.f * m_amount;
        while (m_drip[i] >= 1) {
            m_drip[i] -= 1;
            emit(Kind::Blood, pos + ccp(rnd(-10, 6), rnd(-10, 0)), ccp(rnd(-20, 20), 0), rnd(0.8f, 1.7f), 1.2f, m_blood);
        }
    }

    void updateParticles(float dt) {
        for (size_t n = 0; n < m_parts.size();) {
            auto& q = m_parts[n];
            CCPoint old = q.pos;
            q.vel.y += q.grav * dt;
            if (q.kind == Kind::Smoke || q.kind == Kind::Fire) q.vel = q.vel * (1.f - 2.f * dt);
            q.pos = q.pos + q.vel * dt;
            q.life -= dt;
            bool landed = false;
            if (q.kind == Kind::Blood || q.kind == Kind::Debris) {
                float floor = 90.f;
                if (m_dead) {
                    for (auto const& r : m_solids) {
                        if (r.containsPoint(q.pos) && !r.containsPoint(old)) {
                            floor = old.y >= r.getMaxY() ? r.getMaxY() : q.pos.y;
                        }
                    }
                }
                if (q.pos.y <= floor && old.y >= floor - 0.1f) {
                    landed = true;
                    if (m_stainCount < 600) {
                        m_stainCount++;
                        auto pool = CCSprite::createWithTexture(m_stains->getTexture());
                        pool->setColor(tint3(q.color));
                        pool->setPosition({q.pos.x, floor + rnd(0, 1.f)});
                        fit(pool, q.size * rnd(3.f, 6.f));
                        pool->setScaleY(pool->getScaleY() * 0.35f);
                        m_stains->addChild(pool);
                    }
                }
            }
            if (landed || q.life <= 0) {
                q.s->removeFromParent();
                q = m_parts.back();
                m_parts.pop_back();
                continue;
            }
            float t = q.life / q.max;
            q.s->setPosition(q.pos);
            if (q.kind == Kind::Smoke || q.kind == Kind::Fire) {
                q.s->setOpacity(static_cast<GLubyte>(t * 200));
                fit(q.s, q.size * (2.f - t) * 2.f);
            } else {
                float speed = std::sqrt(q.vel.x * q.vel.x + q.vel.y * q.vel.y);
                fit(q.s, q.size * 1.7f);
                q.s->setRotation(-std::atan2(q.vel.y, q.vel.x) * 57.2958f);
                q.s->setScaleX(q.s->getScaleX() * (1.f + std::min(1.6f, speed * 0.006f)));
            }
            n++;
        }
    }

    void updatePieces(float dt) {
        for (auto& g : m_pieces) {
            if (g.gone) continue;
            g.age += dt;
            CCPoint pos = g.sprite->getPosition();
            if (g.stuck) {
                if (g.age < 4 && rnd(0, 1) < 10 * dt * m_amount) {
                    emit(Kind::Blood, pos + ccp(rnd(-5, 5), -8), CCPointZero, rnd(0.8f, 1.6f), 3.f, m_blood);
                }
                continue;
            }
            g.vel.y -= 700 * dt;
            pos = pos + g.vel * dt;
            float floor = 96;
            for (auto const& r : m_solids) {
                if (r.containsPoint(pos) && g.vel.y < 0) floor = std::max(floor, r.getMaxY() + 4);
            }
            if (g.crashes) {
                emit(Kind::Smoke, pos, ccp(rnd(-15, 15), rnd(0, 30)), 3.5f, 0.8f, {0.12f, 0.1f, 0.1f, 1.f});
                if (rnd(0, 1) < 0.4f) emit(Kind::Fire, pos, CCPointZero, 2.5f, 0.2f, {1.f, 0.6f, 0.15f, 1.f});
                if ((g.vel.y < 0 && pos.y <= floor) || g.age > 1.8f) {
                    g.gone = true;
                    g.sprite->setVisible(false);
                    explode(pos, ccp(0, 100));
                    continue;
                }
            } else if (pos.y <= floor && g.vel.y < 0) {
                pos.y = floor;
                g.vel = ccp(g.vel.x * 0.55f, -g.vel.y * 0.3f);
                g.spin *= 0.4f;
                if (g.vel.y < 25) g.vel = CCPointZero, g.spin = 0;
            }
            g.sprite->setPosition(pos);
            g.sprite->setRotation(g.sprite->getRotation() + g.spin * dt);
        }
    }

    void updateScreen() {
        if (!m_wash) return;
        m_wash->setOpacity(m_dead ? static_cast<GLubyte>(std::min(110.f, m_since * 500.f)) : 0);
        bool hurt = !m_dead && std::max(m_hits[0], m_hits[1]) >= setting<int64_t>("hits-to-die") - 2;
        float beat = std::pow(std::max(0.f, std::sin(m_time * 7.f)), 4.f);
        for (auto e : m_edges) e->setOpacity(hurt ? static_cast<GLubyte>(30 + 90 * beat) : 0);
    }

    void update(float dt) override {
        auto pl = PlayLayer::get();
        if (!pl || pl->m_isPaused || dt <= 0) return;
        dt = std::min(dt, 1.f / 30.f);
        if (!m_built) buildHazards(pl);
        m_time += dt;
        track(pl->m_player1, 0, dt);
        track(pl->m_gameState.m_isDualMode ? pl->m_player2 : nullptr, 1, dt);
        updateRopes(pl, dt);
        updatePieces(dt);
        updateParticles(dt);
        if (m_dead) m_since += dt;
        updateScreen();
        if (m_dead && m_pending && m_since >= m_wait) {
            m_pending = false;
            pl->delayedResetLevel();
        }
    }

    void reset() {
        for (auto& g : m_pieces) g.sprite->removeFromParent();
        m_pieces.clear();
        m_parts.clear();
        m_solids.clear();
        m_grazed.clear();
        for (auto& r : m_ropes) {
            for (auto s : r.parts) s->removeFromParent();
            if (r.tip) r.tip->removeFromParent();
        }
        m_ropes.clear();
        m_struck.clear();
        m_fx->removeAllChildren();
        for (int i = 0; i < 2; i++) {
            m_wounds[i]->removeAllChildren();
            m_hits[i] = 0;
            m_drip[i] = m_cool[i] = m_iframes[i] = 0;
            m_vel[i] = CCPointZero;
        }
        if (!setting<bool>("keep-stains")) {
            m_stains->removeAllChildren();
            m_stainCount = 0;
        }
        m_since = 0;
        m_dead = m_pending = false;
        updateScreen();
    }
};

class $modify(GorePlayLayer, PlayLayer) {
    struct Fields { GoreNode* gore = nullptr; bool softened = false, testMode = false; };

    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        if (!setting<bool>("enabled")) return true;
        m_fields->gore = GoreNode::create();
        m_objectLayer->addChild(m_fields->gore, 1000);
        m_fields->gore->addScreen(this);
        return true;
    }

    void destroyPlayer(PlayerObject* player, GameObject* object) {
        bool wasDead = player && player->m_isDead;
        auto gore = m_fields->gore;
        if (gore && !gore->m_dead && player && !player->m_isDead && isHazard(object) &&
            object != m_anticheatSpike && setting<bool>("survive-hits")) {
            int i = player == m_player2 ? 1 : 0;
            if (gore->m_struck.count(object) || gore->m_iframes[i] > 0) return;
            if (gore->m_hits[i] + 1 < setting<int64_t>("hits-to-die")) {
                // surviving a hit is like noclip, so this attempt must not save progress
                if (!m_fields->softened) {
                    m_fields->softened = true;
                    m_fields->testMode = m_isTestMode;
                    m_isTestMode = true;
                }
                gore->hit(player, object, i);
                return;
            }
        }
        PlayLayer::destroyPlayer(player, object);
        if (!gore || gore->m_dead || !player || wasDead || !player->m_isDead) return;

        gore->m_dead = true;
        gore->m_wait = static_cast<float>(setting<double>("respawn-time"));
        gore->collectSolids(m_objects, player->getPosition());
        gore->kill(player, object, player == m_player2 ? 1 : 0);
        player->setVisible(false);
        if (m_gameState.m_isDualMode) {
            auto other = player == m_player1 ? m_player2 : m_player1;
            if (other) {
                gore->kill(other, nullptr, other == m_player2 ? 1 : 0);
                other->setVisible(false);
            }
        }
        if (setting<bool>("sound")) FMODAudioEngine::sharedEngine()->playEffect("squish.ogg"_spr);
    }

    void delayedResetLevel() {
        auto gore = m_fields->gore;
        if (gore && gore->m_dead && gore->m_since < gore->m_wait) {
            gore->m_pending = true;
            return;
        }
        PlayLayer::delayedResetLevel();
    }

    void resetLevel() {
        if (m_fields->softened) {
            m_isTestMode = m_fields->testMode;
            m_fields->softened = false;
        }
        PlayLayer::resetLevel();
        if (m_fields->gore) m_fields->gore->reset();
    }
};

// hide the normal death explosion so it doesn't cover the gore
class $modify(PlayerObject) {
    void playDeathEffect() {
        if (PlayLayer::get() && setting<bool>("enabled")) return;
        PlayerObject::playDeathEffect();
    }
};
