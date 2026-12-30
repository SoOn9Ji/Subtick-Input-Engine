#include "../engine/split_balance.hpp"
#include "../runtime.hpp"
#include "../../flight.hpp"
#include "../../input_relay.hpp"
#include "../../death_draw.hpp"
#include "../../wave_estimate.hpp"
#include "../../wave_lead.hpp"

#include "../engine/subtick_engine.hpp"
#include "../engine/movement_plan.hpp"

#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PlayerObject.hpp>

#include <algorithm>
#include <cmath>
#include <utility>

#ifdef GEODE_IS_WINDOWS
#include <windows.h>
#endif

using namespace geode::prelude;
using wayago::cbt::InputMode;
using wayago::cbt::detail::Runtime;
using wayago::cbt::detail::SubtickEngine;
namespace uie {
    extern RelayWindow earlyWindow;
    std::uint64_t relayAttempt();
    bool earlyEnabled();
    bool savedDeathHitboxes(PlayLayer*);
    bool drainBeforeUpdate(PlayLayer* layer,bool early=false);
    bool waveDisplayAllowed(PlayLayer* layer);
    void relayApplied(double stamp, bool down);
    void beforeExternalDelta(GJBaseGameLayer* layer);
    double observeFrame(PlayLayer* layer);
    void finishObservedFrame(PlayLayer* layer);
    bool beforeRestart(PlayLayer* layer);
    bool afterRestart(PlayLayer* layer);
    void firstPhysics(PlayLayer* layer);
}

namespace {
    using wayago::cbt::detail::LayerWindow;
    LayerWindow s_window;
    unsigned s_extraUpdates=0, s_extraRotations=0, s_extraDeltas=0;
bool s_openTick = false, s_betweenSteps = false, s_dualClock = false;
    using wayago::cbt::detail::MotionContext;
    MotionContext motionContext(PlayerObject* p) {
        return {double(p->m_playerSpeed),double(p->m_vehicleSize),double(p->m_gravity),
                double(p->m_gravityMod),bool(p->m_isOnGround),bool(p->m_isOnSlope),bool(p->m_inputsLocked)};
    }
    bool s_relative=false, s_balanceEnabled=false, s_symmetric=false;
    struct FlightBalance {
        wayago::cbt::detail::SplitBalance clock;
        MotionContext context{};
        PlayerObject* owner=nullptr;
        std::uint64_t generation=0;
        unsigned mode=0;
        bool flipped=false;
        bool matches(PlayerObject* p,std::uint64_t gen,unsigned current) const {
            return owner==p && generation==gen && mode==current &&
                flipped==p->m_isUpsideDown && context==motionContext(p);
        }
    };
    FlightBalance s_balance;
    uie::PortalStamp portalStamp(PlayerObject* p){
        return {reinterpret_cast<std::uintptr_t>(p->m_lastActivatedPortal),
            p->m_lastPortalPos.x,p->m_lastPortalPos.y};
    }
    uie::ExitPose exitPose(GameObject* o){
        auto const& r=o->m_objectRect;
        return {o->m_positionX,o->m_positionY,o->m_lastPosition.x,o->m_lastPosition.y,
                r.origin.x,r.origin.y,r.size.width,r.size.height,o->m_objectRadius,
                o->m_uniqueID,int(o->m_objectType),bool(o->m_isActivated)};
    }
    bool stableFlightPortal(PlayerObject* p,uie::PortalStamp prior){
        return uie::stableFlightPortal(prior,portalStamp(p),p->m_wasTeleported,
            p->m_touchedGravityPortal,p->m_isBeingSpawnedByDualPortal);
    }
    struct ExitWatch {
        Ref<GameObject> object;
        uie::ExitPose pose{};
        // SDK 6.1 Ref move assignment overwrites a retained destination.
        // Force copy assignment even on prefix reset to release the old node.
        ExitWatch& operator=(ExitWatch const&)=default;
        bool unchanged() const {
            auto* o=object.data();
            return o && !o->m_isObjectRectDirty && !o->m_isDisabled && !o->m_isGroupDisabled &&
                !o->m_canRotateFree && pose==exitPose(o);
        }
    };
    struct Prefix {
        PlayLayer* layer = nullptr;
        PlayerObject* player = nullptr;
        CCPoint position{};
        float elapsed = 0;
        bool deferredShip = false;
        bool dispatched = false;
        double horizon=0, velocity=0;
        std::uint64_t generation=0;
        CCPoint endpoint{};
        unsigned mode=0;
        bool down=false, flipped=false;
        MotionContext context{};
        wayago::cbt::detail::RelativeMotion relative{};
        wayago::cbt::detail::MotionRemainder remainder{};
        uie::WaveEstimate estimate{};
        double firstVisit=0;
        float cadenceGain=1,conservativeGain=1;
        uie::MiniClearance clearance{};
        uie::PortalStamp portal{};
        ExitWatch watches[2]{};
        unsigned watchCount=0;
        bool uncertain=false;
        float visitY=0;
        bool visitValid=false,continuous=false;
    };
    Prefix s_prefix;
    unsigned s_planned=0,s_used=0;
    bool s_frameTarget=false;
    unsigned s_covered=0,s_newEdge=0,s_extendedPlan=0;
    uie::WaveAudit s_waveAudit,s_shipAudit;
    uie::PendingView s_confirmation;
    uie::LeadSafety s_lead,s_shipLead;
    struct MiniStats {
        bool enabled=false;
        uie::PortalStamp armedPortal{};
        bool checkPortal=false;
        unsigned stale=0,transfers=0;
        unsigned teleport=0,moving=0;
        unsigned visits=0,seen=0,ignored=0,overflow=0,limited=0,skipped=0,recovered=0,cleared=0,exits=0;
    } s_mini;

    PlayLayer* s_engineLayer = nullptr;
    PlayLayer* s_restarting = nullptr;
    bool s_firstPhysicsPending=false;
    bool s_fullModeArmed = false;
    bool s_customTimelineActive = false;
    bool s_midStep = false;
    bool s_skipNextPlayer2Update = false;
    bool s_player1Split = false;
    bool s_player2Split = false;
    bool s_player1ShipRotationDeferred = false;
    bool s_player2ShipRotationDeferred = false;
    bool s_replayingShipRotation = false;
    CCPoint s_player1Position;
    CCPoint s_player2Position;
    float s_finalRotationDelta = 0.0f, s_secondRotationDelta = 0.0f;
    float s_fullStepDelta = 0.0f;

    void clearSplitState() {
        s_midStep = false;
        s_skipNextPlayer2Update = false;
        s_player1Split = false;
        s_player2Split = false;
        s_player1ShipRotationDeferred = false;
        s_player2ShipRotationDeferred = false;
        s_replayingShipRotation = false;
        s_finalRotationDelta = s_secondRotationDelta = 0.0f;
        s_fullStepDelta = 0.0f;
    }

    bool isCurrentPlayLayer(GJBaseGameLayer* gameLayer, PlayLayer* playLayer) {
        return playLayer && static_cast<GJBaseGameLayer*>(playLayer) == gameLayer &&
               playLayer->getParent() != nullptr;
    }

    bool canScheduleSubticks(GJBaseGameLayer* gameLayer, PlayLayer* playLayer) {
        if (!isCurrentPlayLayer(gameLayer, playLayer) || playLayer->m_playerDied ||
            GameManager::sharedState()->getEditorLayer() != nullptr) {
            return false;
        }

#ifdef GEODE_IS_WINDOWS
        if (GetFocus() == nullptr) {
            return false;
        }
#endif

        return playLayer->getParent()->getChildByType<PauseLayer>(0) == nullptr &&
               playLayer->getChildByType<EndLevelLayer>(0) == nullptr;
    }

    bool canSplitPlayer(PlayerObject* player) {
        return player && (player->m_isOnGround ||
                          (player->m_touchingRings && player->m_touchingRings->count() != 0) ||
                          player->m_isDashing || player->m_isDart || player->m_isBird ||
                          player->m_isShip || player->m_isSwing);
    }

    bool shouldSplitPlayer(PlayerObject* player, InputMode mode) {
        return player && (mode == InputMode::ExactSubtick || canSplitPlayer(player));
    }

    bool usesSubtickTimeline(InputMode mode) {
        return mode == InputMode::ExactSubtick || mode == InputMode::CompatibilitySubtick;
    }

    void resetCollisionLog(PlayerObject* player) {
        player->m_collisionLogTop->removeAllObjects();
        player->m_collisionLogBottom->removeAllObjects();
        player->m_collisionLogLeft->removeAllObjects();
        player->m_collisionLogRight->removeAllObjects();
        player->m_lastCollisionLeft = -1;
        player->m_lastCollisionRight = -1;
        player->m_lastCollisionBottom = -1;
        player->m_lastCollisionTop = -1;
    }

    template <class Stop>
    bool finishIntermediateSegment(PlayLayer* playLayer, PlayerObject* player, float segmentDelta,
                                   float fullStepDelta, Stop const& stop, bool* changed=nullptr) {
        bool const watch=(uie::flight.enabled || changed) && player==playLayer->m_player1 &&
            !playLayer->m_gameState.m_isDualMode && !player->m_isPlatformer &&
            (player->m_isShip || player->m_isDart);
        float x=0,y=0;
        double beginMotion=0,vy=0;
        bool ground=false,slope=false,ship=false,flipped=false,dart=false;
        MotionContext prior{};
        if(watch){
            auto pos=player->getPosition();
            prior=motionContext(player); dart=player->m_isDart;
            x=pos.x; y=pos.y; vy=player->m_yVelocity;
            ground=player->m_isOnGround; slope=player->m_isOnSlope;
            ship=player->m_isShip; flipped=player->m_isUpsideDown;
        }
        playLayer->checkCollisions(
            player, player->m_isOnSlope && !player->m_isDart ? fullStepDelta : 0.0f, true);
        if (stop()) return false;
        if(watch){
            auto pos=player->getPosition();
            unsigned flags=(x!=pos.x || y!=pos.y) ? 2u : 0u;
            if(vy!=player->m_yVelocity) flags|=4;
            if(ground!=player->m_isOnGround || slope!=player->m_isOnSlope ||
               ship!=player->m_isShip || dart!=player->m_isDart || flipped!=player->m_isUpsideDown) flags|=8;
            flags|=prior.transitionMask(motionContext(player));
            if(changed) *changed=wayago::cbt::detail::collisionChangedMotion(flags);
            if(uie::flight.enabled) uie::flight.collision(flags,player->m_yVelocity,pos.x,pos.y);
        }
        player->updateRotation(segmentDelta);
        if (stop()) return false;
        resetCollisionLog(player);
        return true;
    }
    unsigned form(PlayerObject* p) {
        return unsigned(p->m_isDart) | (unsigned(p->m_isShip)<<1) |
            (unsigned(p->m_isBall)<<2) | (unsigned(p->m_isBird)<<3) |
            (unsigned(p->m_isRobot)<<4) | (unsigned(p->m_isSpider)<<5) |
            (unsigned(p->m_isSwing)<<6);
    }
    struct Contact {
        bool ground, flipped, slope;
        unsigned mode;
        MotionContext surface{};
        explicit Contact(PlayerObject* p) : ground(p && p->m_isOnGround),
            flipped(p && p->m_isUpsideDown), slope(p && p->m_isOnSlope), mode(p ? form(p) : 0) {
            if (ground && (mode & 3u)) surface=motionContext(p);
        }
        void beforeMove(PlayerObject* p) {
            // A zero-phase command or the other player can change the state
            // after step entry but before this player actually moves.
            if (ground && (mode & 3u) && (!p->m_isOnGround ||
                mode!=form(p) || flipped!=p->m_isUpsideDown ||
                !surface.sameFlightSurface(motionContext(p)))) ground=false;
        }
        void restore(PlayerObject* p) const {
            if (!ground || p->m_isOnGround) return;
            if ((mode & 3u) && !surface.sameFlightSurface(motionContext(p))) return;
            if (wayago::cbt::detail::retainGround(ground,p->m_isOnGround,
                (p->m_yVelocity<0.0) != p->m_isUpsideDown,
                flipped==p->m_isUpsideDown && slope==p->m_isOnSlope && mode==form(p)))
                p->m_isOnGround=true;
        }
    };
    bool soloReady(PlayLayer* layer, PlayerObject* player, bool requireEmpty=true) {
        return player && !layer->m_isPaused && !layer->m_playerDied &&
            !layer->m_gameState.m_isDualMode && layer->m_gameState.m_timeWarp==1.f &&
            !player->m_isDead && !player->m_isDashing && !player->m_isPlatformer &&
            !player->m_isOnSlope && (!requireEmpty || layer->m_queuedButtons.empty()) &&
            (!player->m_touchingRings || !player->m_touchingRings->count());
    }
    // Snapshot movement only, excluding subsequent explicit collision passes.
    // Finish only after the existing lifetime checks at each call site.
    struct MotionSample {
        uie::FlightTrace::CallbackMark entry{};
        double beginMotion=0,vy=0;
        CCPoint pos{};
        unsigned mode=0;
        bool active=false, flipped=false;
        std::uint8_t startContact=0;
        uie::FlightTrace::Thrust thrust;
        float speed=0;
        static int held(PlayerObject* p){
            auto const& buttons=p->m_holdingButtons;
            auto it=buttons.find(1);
            return it==buttons.end() ? -1 : int(it->second);
        }
        static bool freeFlight(PlayerObject* p){
            return !p->m_isOnGround && !p->m_isOnSlope && !p->m_isDashing && !p->m_inputsLocked;
        }
        MotionSample(PlayLayer* layer,PlayerObject* p) {
            if(!uie::flight.enabled || layer->m_gameState.m_isDualMode ||
               p->m_isPlatformer || !(p->m_isShip || p->m_isDart)) return;
            if(uie::flight.stamp>0){
                beginMotion=geode::utils::getInputTimestamp();
                if(uie::flight.open) uie::flight.motionBoundary(SubtickEngine::get().boundary(),beginMotion);
            }
            entry=uie::flight.mark();
            active=true; vy=p->m_yVelocity; pos=p->getPosition();
            startContact=(p->m_isOnGround?1:0)|(p->m_isOnSlope?2:0)|
                         (p->m_isDashing?4:0)|(p->m_inputsLocked?8:0)|
                         (layer->m_levelEndAnimationStarted?16:0)|(layer->m_hasCompletedLevel?32:0)|
                         (p->m_isLocked?64:0)|(p->m_controlsDisabled?128:0);
            mode=form(p); flipped=p->m_isUpsideDown;
            if(s_lead.pending && s_mini.checkPortal &&
               !s_mini.armedPortal.matches(portalStamp(p),p->m_wasTeleported)){
                ++s_mini.transfers;
                s_lead.cancel();
            }
            if(s_lead.pending)
                s_lead.check(SubtickEngine::get().generation(),uie::flight.tick,mode==1u && flipped==s_lead.flipped,pos.y);
            if(s_shipLead.pending)
                s_shipLead.check(SubtickEngine::get().generation(),uie::flight.tick,mode==2u && flipped==s_shipLead.flipped,pos.y);
            if(s_confirmation.armed)
                s_confirmation.confirm(SubtickEngine::get().generation(),uie::flight.tick,p->m_isDart,pos.y,
                    (p->m_isDart?s_waveAudit:s_shipAudit).afterContact);
            if(p->m_isShip || p->m_isDart){
                speed=p->m_playerSpeed;
                thrust={p->m_gravity,p->m_gravityMod,p->m_vehicleSize,held(p),
                    freeFlight(p) && layer->m_gameState.m_timeWarp==1.f,p->m_isAccelerating,false,
                    p->m_isDart ? p->m_speedMultiplier : p->m_fallSpeed};
            }
        }
        void finish(PlayerObject* p,float dt) const {
            if(!active || mode!=form(p) || flipped!=p->m_isUpsideDown) return;
            auto end=p->getPosition();
            auto& trace=uie::flight;
            trace.segment(vy,p->m_yVelocity,dt,pos.x,pos.y,end.x,end.y,p->m_isDart,flipped,beginMotion,startContact,entry);
            if((p->m_isShip || p->m_isDart) && dt>0 && trace.enabled){
                auto data=thrust;
                data.acceleratingAfter=p->m_isAccelerating;
                data.free=data.free && freeFlight(p) && speed==p->m_playerSpeed &&
                    data.gravity==p->m_gravity && data.multiplier==p->m_gravityMod &&
                    data.size==p->m_vehicleSize && data.button==held(p);
                trace.thrust(data);
            }
        }
    };
    void openTick(PlayLayer* layer,float gain,float conservative) {
        auto& engine=SubtickEngine::get();
        auto player=layer->m_player1;
        if (s_player1Split || !soloReady(layer,player)) return;
        bool const extending=s_prefix.layer!=nullptr;
        if (extending) {
            if (!s_prefix.dispatched || !s_prefix.horizon || s_prefix.layer!=layer ||
                s_prefix.player!=player || s_prefix.generation!=engine.generation()) return;
            auto pos=player->getPosition();
            if (((player->m_isShip || player->m_isDart) && !stableFlightPortal(player,s_prefix.portal)) ||
                pos.x!=s_prefix.endpoint.x || pos.y!=s_prefix.endpoint.y ||
                s_prefix.velocity!=player->m_yVelocity || s_prefix.mode!=form(player) ||
                s_prefix.flipped!=player->m_isUpsideDown || s_prefix.context!=motionContext(player)) {
                s_prefix.horizon=0;
                return;
            }
        }
        auto initialForm=form(player);
        Contact grounded(player);
        wayago::cbt::detail::OpenSlice tail;
        auto slice=extending ? engine.previewContinuation(s_prefix.elapsed,s_prefix.horizon,s_prefix.down)
                             : engine.previewOpen(tail);
        if (!slice) return;
        auto generation=engine.generation();
        auto const initialMotion=motionContext(player);
        Ref<PlayerObject> retain(player);
        auto invalid=[&] {
            return generation!=engine.generation() || s_engineLayer!=layer || s_prefix.layer!=layer ||
                PlayLayer::get()!=layer || !layer->getParent() || layer->m_playerDied ||
                layer->m_isPaused || layer->m_player1!=player || player->m_isDead;
        };
        if (extending) s_prefix.horizon=0;
        else {
            s_prefix={layer,player,player->getPosition(),slice.elapsed};
            if(player->m_isShip || player->m_isDart) s_prefix.portal=portalStamp(player);
        }
        s_midStep=true;
        s_player1Split=true;
        s_player1ShipRotationDeferred=extending && s_prefix.deferredShip;
        struct Guard {
            ~Guard(){
                if (s_prefix.layer) s_prefix.deferredShip=s_player1ShipRotationDeferred;
                s_player1Split=false;
                s_player1ShipRotationDeferred=false;
                s_midStep=false;
            }
        } guard;
        for (bool second=extending;;second=true) {
            if(second){
                if(s_prefix.remainder.duration>0) ++s_extendedPlan;
                s_prefix.remainder={};
            }
            auto delta=second ? slice.elapsed-s_prefix.elapsed : slice.elapsed;
            if(s_relative && (player->m_isShip || player->m_isDart))
                delta=s_prefix.relative.advance(slice.exactPhase,delta);
            // Publish cumulative progress before callbacks that may reset the level.
            s_prefix.elapsed=slice.elapsed;
            MotionSample sample(layer,player);
            player->update(delta);
            if (invalid()) return;
            sample.finish(player,delta);
            if (!second) grounded.restore(player);
            bool contact=false;
            if (!finishIntermediateSegment(layer,player,delta,.25f,invalid,second ? nullptr : &contact)) return;
            if (!soloReady(layer,player) || form(player)!=initialForm) return;
            if (second ? !engine.takeTail(slice,extending) : !engine.takeOpen(slice,tail)) return;
            s_prefix.dispatched=true;
            bool const watchButton=uie::flight.enabled && player->m_isShip;
            double const beforeButton=player->m_yVelocity;
            auto const beforePosition=player->getPosition();
            layer->handleButton(slice.edge.push,1,true);
            if (invalid()) return;
            if(!second && (player->m_isShip || player->m_isDart)){
                auto pos=player->getPosition();
                if(pos.x!=beforePosition.x || pos.y!=beforePosition.y ||
                   !stableFlightPortal(player,s_prefix.portal)) contact=true;
            }
            if ((player->m_isShip || player->m_isDart) &&
                wayago::cbt::detail::buttonImpulse(beforeButton,player->m_yVelocity)) contact=true;
            if(watchButton && player->m_isShip) uie::flight.button(beforeButton,player->m_yVelocity);
            if(uie::flight.enabled) uie::flight.exactPhase=slice.exactPhase;
            engine.recordInputApplied(slice.edge,slice.linear,double(slice.elapsed)*4,true,true);
            uie::relayApplied(slice.edge.timestamp,slice.edge.push);
            // A contact or portal invalidates only the speculative continuation.
            // Leave any remaining command in Timeline for the native step.
            if (!second && (contact || invalid() || initialMotion!=motionContext(player) ||
                grounded.flipped!=player->m_isUpsideDown || initialMotion.locked)) return;
            if (!second && !tail && !invalid() && soloReady(layer,player) && form(player)==initialForm) {
                s_prefix.context=initialMotion;
                s_prefix.generation=generation;
                s_prefix.horizon=engine.boundary();
                s_prefix.cadenceGain=gain;
                s_prefix.conservativeGain=conservative;
                s_prefix.endpoint=player->getPosition();
                s_prefix.velocity=player->m_yVelocity;
                s_prefix.mode=initialForm;
                s_prefix.down=slice.edge.push;
                s_prefix.flipped=player->m_isUpsideDown;
                bool prepare=engine.near480() && (player->m_isShip || player->m_isDart);
                auto remaining=[&]{
                    return wayago::cbt::detail::MotionRemainder::prepare(
                        s_prefix.elapsed,s_prefix.relative,s_relative);
                };
                if(prepare){
                    s_prefix.remainder=remaining();
                    ++s_planned;
                    s_covered+=wayago::cbt::detail::MotionRemainder::coversWindow(engine.tickStart(),engine.boundary());
                }
                if(uie::flight.enabled && player->m_isDart && MotionSample::freeFlight(player) &&
                   s_prefix.position.y!=s_prefix.endpoint.y){
                    float rest=prepare?s_prefix.remainder.duration:remaining().duration;
                    s_prefix.estimate=uie::WaveEstimate::make(s_prefix.endpoint.y,
                        uie::WaveEstimate::speedMagnitude(player->m_playerSpeed,s_prefix.velocity),
                        rest,s_prefix.down,s_prefix.flipped,player->m_vehicleSize);
                    s_waveAudit.issued+=s_prefix.estimate.valid;
                } else if(uie::flight.enabled && player->m_isShip && MotionSample::freeFlight(player) &&
                          player->m_gravityMod==1.f && !s_balanceEnabled){
                    float rest=prepare?s_prefix.remainder.duration:remaining().duration;
                    s_prefix.estimate=uie::shipEstimate(s_prefix.endpoint.y,s_prefix.velocity,rest,
                        s_prefix.down,s_prefix.flipped,player->m_vehicleSize);
                    s_shipAudit.issued+=s_prefix.estimate.valid;
                }
            }
            if (second || !tail || invalid() || !soloReady(layer,player) ||
                form(player)!=initialForm || !engine.pendingTail(tail)) return;
            slice=tail;
        }
    }
} // namespace

class $modify(UIEEarlyRelay, GJBaseGameLayer) {
    static void onModify(auto& self) {
        (void)self.setHookPriority("GJBaseGameLayer::update", Priority::VeryEarlyPre);
    }
    void update(float dt) {
        if (!uie::earlyWindow.owner && uie::earlyEnabled() && !s_window.current && !s_restarting && !s_midStep &&
            dt>0 && std::isfinite(dt) && Runtime::get().isActive() &&
            Runtime::get().mode()==InputMode::ExactSubtick) {
            auto layer=PlayLayer::get();
            if(layer && layer==s_engineLayer && canScheduleSubticks(this,layer)){
                Ref<PlayLayer> keep(layer);
                uie::RelayWindow::Scope scope(uie::earlyWindow,static_cast<GJBaseGameLayer*>(this),uie::relayAttempt());
                if(!uie::drainBeforeUpdate(layer,true)) return;
                GJBaseGameLayer::update(dt);
                return;
            }
        }
        GJBaseGameLayer::update(dt);
    }
};

class $modify(ClickBetweenTicksGameLayer, GJBaseGameLayer) {
    struct Fields {
        bool capturedOriginalMode = false;
        bool originalClickBetweenSteps = false;
        bool originalClickOnSteps = false;
        uie::LeadCadence leadCadence;
        uie::FrameRecovery recovery;
        uie::DeathDraw deathDraw;
    };

  public:
    static void onModify(auto& self) {
        (void)self.setHookPriority("GJBaseGameLayer::getModifiedDelta", Priority::VeryEarly);
        // Keep one extra drain, as close to the original update as possible.
        (void)self.setHookPriority("GJBaseGameLayer::update", Priority::VeryLatePre);
    }

    // Measure the entire outer pass separately. Its object callbacks are nested.
    int checkCollisions(PlayerObject* p,float dt,bool ignoreDamage){
        auto& trace=uie::flight;
        static thread_local bool measuring=false;
        if(!trace.enabled || s_midStep || s_restarting || measuring ||
           this!=static_cast<GJBaseGameLayer*>(s_engineLayer) || !p || p!=m_player1 ||
           m_gameState.m_isDualMode || !trace.ownsBoundary(SubtickEngine::get().generation()))
            return GJBaseGameLayer::checkCollisions(p,dt,ignoreDamage);
        auto const gen=SubtickEngine::get().generation();
        auto const step=trace.tick;
        auto const before=p->getPosition();
        double const v=p->m_yVelocity;
        auto const context=motionContext(p);
        auto const portal=portalStamp(p);
        auto const mode=form(p);
        bool const flipped=p->m_isUpsideDown,teleported=p->m_wasTeleported;
        measuring=true;
        struct Guard { bool& flag; ~Guard(){flag=false;} } guard{measuring};
        int const result=GJBaseGameLayer::checkCollisions(p,dt,ignoreDamage);
        if(!s_restarting && this==static_cast<GJBaseGameLayer*>(s_engineLayer) &&
           gen==SubtickEngine::get().generation() && p==m_player1 && !m_playerDied &&
           !m_gameState.m_isDualMode && !p->m_isDead){
            auto const after=p->getPosition();
            unsigned mask=context.transitionMask(motionContext(p));
            if(mode!=form(p)) mask|=1;
            if(flipped!=p->m_isUpsideDown) mask|=2;
            if(!portal.matches(portalStamp(p),false)) mask|=4;
            if(!teleported && p->m_wasTeleported) mask|=8;
            trace.fullPass(gen,step,double(after.x)-before.x,double(after.y)-before.y,p->m_yVelocity-v,mask);
        }
        return result;
    }

    void collisionCheckObjects(PlayerObject* p,std::vector<GameObject*>* objects,int count,float dt){
        // Observe only the native broad phase of the first solo prefix.
        // Keep only bounded, retained exit candidates until prefix disposal.
        if(s_mini.enabled && s_midStep && p && p==s_prefix.player && !s_prefix.dispatched &&
           static_cast<GJBaseGameLayer*>(s_prefix.layer)==this && p->m_isDart &&
           p->m_vehicleSize==.6f && objects && count>=0){
            auto& c=s_prefix.clearance;
            c.seen=true;
            if(size_t(count)>objects->size() || unsigned(count)>128u-c.scanned) c.overflow=true;
            if(!c.overflow){
                auto pos=p->getPosition();
                c.scanned+=unsigned(count);
                for(int i=0;i<count;++i){
                    auto* o=(*objects)[i];
                    if(!o || o->m_isDisabled || o->m_isGroupDisabled) continue;
                    using T=GameObjectType;
                    bool portal=true;
                    switch(o->m_objectType){
                        case T::Solid: case T::Hazard: case T::AnimatedHazard:
                        case T::Breakable: case T::Slope: portal=false;break;
                        case T::InverseGravityPortal: case T::NormalGravityPortal: case T::GravityTogglePortal:
                        case T::ShipPortal: case T::CubePortal: case T::WavePortal: case T::BallPortal:
                        case T::SpiderPortal: case T::SwingPortal: case T::RobotPortal: case T::UfoPortal:
                        case T::MiniSizePortal: case T::RegularSizePortal: case T::TeleportPortal:
                        case T::DualPortal: case T::SoloPortal: case T::NormalMirrorPortal:
                        case T::InverseMirrorPortal: break;
                        default:
                            if(!((o->m_objectID>=200 && o->m_objectID<=203) || o->m_objectID==1334)) continue;
                    }
                    if(o->m_isObjectRectDirty){ ++c.ignored;continue; }
                    auto const& r=o->m_objectRect;
                    bool fixedExit=(portal || o->m_objectType==T::AnimatedHazard) &&
                        !o->m_canRotateFree && !p->m_wasTeleported && !p->m_touchedGravityPortal &&
                        o!=p->m_lastActivatedPortal && o->m_objectType!=T::TeleportPortal &&
                        o->m_objectType!=T::DualPortal && o->m_objectType!=T::SoloPortal &&
                        uie::MiniClearance::stationary(o->m_positionX,o->m_positionY,
                            o->m_lastPosition.x,o->m_lastPosition.y,o->m_startPosition.x,o->m_startPosition.y);
                    if(fixedExit && !portal){
                        // Only accept circular hazards fully covered by the cached box.
                        fixedExit=uie::MiniClearance::coversCircle(o->m_positionX,o->m_positionY,
                            o->m_objectRadius,r.origin.x,r.origin.y,r.size.width,r.size.height);
                    }
                    float reserve=-1.f;
                    if(!fixedExit && !o->m_canRotateFree && !p->m_wasTeleported &&
                       !p->m_touchedGravityPortal && !p->m_isBeingSpawnedByDualPortal){
                        if(o->m_objectType==T::TeleportPortal){
                            bool still=uie::MiniClearance::stationary(o->m_positionX,o->m_positionY,
                                o->m_lastPosition.x,o->m_lastPosition.y,o->m_startPosition.x,o->m_startPosition.y);
                            reserve=uie::MiniClearance::teleportReserve(still,o->m_isActivated,
                                o==p->m_lastActivatedPortal);
                        } else if((o->m_objectType==T::AnimatedHazard ||
                                   (o->m_objectType==T::Hazard && o->m_hasAnimatedChild)) &&
                            uie::MiniClearance::coversCircle(o->m_positionX,o->m_positionY,o->m_objectRadius,
                                r.origin.x,r.origin.y,r.size.width,r.size.height)){
                            reserve=uie::MiniClearance::movingReserve(o->m_positionX-o->m_lastPosition.x,
                                o->m_positionY-o->m_lastPosition.y,o->m_positionY-pos.y);
                        }
                    }
                    auto watched=c.watched;
                    c.include(pos.x,pos.y,r.origin.x,r.origin.y,r.size.width,r.size.height,portal,
                              o->m_objectType==T::Solid,
                              (o->m_objectType==T::Hazard || o->m_objectType==T::Slope) &&
                              !o->m_hasAnimatedChild && !o->m_canRotateFree && !o->m_isGripSlope,fixedExit,reserve);
                    if(c.watched!=watched){
                        bool known=false;
                        for(unsigned k=0;k<s_prefix.watchCount;++k)
                            known|=s_prefix.watches[k].object.data()==o;
                        if(!known){
                            if(s_prefix.watchCount>=2) s_prefix.uncertain=true;
                            else s_prefix.watches[s_prefix.watchCount++]={Ref<GameObject>(o),exitPose(o)};
                        }
                    }
                }
            }
        }
        auto& trace=uie::flight;
        if(trace.enabled && !s_midStep && !s_restarting && this==static_cast<GJBaseGameLayer*>(s_engineLayer) &&
           p && p==m_player1 && !m_gameState.m_isDualMode &&
           trace.ownsBoundary(SubtickEngine::get().generation())){
            auto const gen=SubtickEngine::get().generation();
            auto const step=trace.tick;
            auto const before=p->getPosition();
            double const v=p->m_yVelocity;
            GJBaseGameLayer::collisionCheckObjects(p,objects,count,dt);
            if(!s_restarting && this==static_cast<GJBaseGameLayer*>(s_engineLayer) && gen==SubtickEngine::get().generation() &&
               p==m_player1 && !m_playerDied && !m_gameState.m_isDualMode){
                auto const after=p->getPosition();
                trace.objectPass(gen,step,double(after.x)-before.x,double(after.y)-before.y,p->m_yVelocity-v);
            }
            return;
        }
        GJBaseGameLayer::collisionCheckObjects(p,objects,count,dt);
    }

    void applyConfiguredMode() {
        if (!m_fields->capturedOriginalMode) {
            m_fields->capturedOriginalMode = true;
            m_fields->originalClickBetweenSteps = m_clickBetweenSteps;
            m_fields->originalClickOnSteps = m_clickOnSteps;
        }

        auto& runtime = Runtime::get();
        auto playLayer = PlayLayer::get();
        auto currentPlayLayer = isCurrentPlayLayer(this, playLayer) ? playLayer : nullptr;

        if (!runtime.isActive()) {
            if (currentPlayLayer && s_engineLayer == currentPlayLayer && s_fullModeArmed) {
                if (s_customTimelineActive) {
                    SubtickEngine::get().flushToVanilla(currentPlayLayer);
                } else {
                    SubtickEngine::get().resetForLayer(currentPlayLayer);
                }
                s_fullModeArmed = false;
                s_customTimelineActive = false;
            }
            m_clickBetweenSteps = m_fields->originalClickBetweenSteps;
            m_clickOnSteps = m_fields->originalClickOnSteps;
            return;
        }

        if (!usesSubtickTimeline(runtime.mode())) {
            if (currentPlayLayer && s_engineLayer == currentPlayLayer && s_fullModeArmed) {
                if (s_customTimelineActive) {
                    SubtickEngine::get().flushToVanilla(currentPlayLayer);
                } else {
                    SubtickEngine::get().resetForLayer(currentPlayLayer);
                }
                s_fullModeArmed = false;
                s_customTimelineActive = false;
            }
            m_clickBetweenSteps = false;
            m_clickOnSteps = true;
            return;
        }

        if (currentPlayLayer && !s_fullModeArmed) {
            SubtickEngine::get().resetForLayer(currentPlayLayer);
            s_engineLayer = currentPlayLayer;
            s_fullModeArmed = true;
            s_customTimelineActive = false;
        }

        if (currentPlayLayer && s_engineLayer == currentPlayLayer && s_customTimelineActive) {
            m_clickBetweenSteps = false;
            m_clickOnSteps = false;
        } else {
            m_clickBetweenSteps = true;
            m_clickOnSteps = false;
        }
    }

    bool init() {
        if (!GJBaseGameLayer::init()) {
            return false;
        }

        applyConfiguredMode();
        return true;
    }

    // This scope owns only the art node, not PlayerObject, the hitbox or trail.
    // Always delegate the traversal exactly once, including on early rejection.
    bool visitFlightArt(PlayLayer* layer,uie::LeadSafety& gate) {
        auto& engine=SubtickEngine::get();
        auto* p=layer->m_player1;
        bool ship=s_prefix.mode==2u;
        if(!s_prefix.continuous || (!ship && s_prefix.mode!=1u) || !s_prefix.dispatched ||
           !s_customTimelineActive || !s_openTick || s_restarting || !engine.scheduledFrame() ||
           !Runtime::get().isActive() || Runtime::get().mode()!=InputMode::ExactSubtick ||
           !uie::waveDisplayAllowed(layer) || !MotionSample::freeFlight(p) ||
           p->m_isHidden || p->m_isSideways || p->m_wasTeleported || p->m_isCollidingWithSlope ||
           p->m_isSliding || p->m_isLocked || p->m_yVelocity!=s_prefix.velocity ||
           p->m_gravityMod!=1.f || !p->getParent()) return false;
        auto& trace=uie::flight;
        if(!trace.enabled || trace.clipped || trace.edges!=1 || !trace.open ||
           trace.samples.size()>=trace.capacity || trace.motion.size()!=trace.committed+1 ||
           trace.motion.back().collision!=1u) return false;
        // Reject stale estimates, transitions in speed, or an already advanced pose.
        double speed=uie::WaveEstimate::speedMagnitude(p->m_playerSpeed,0);
        if(!speed || (!ship && std::abs(speed-std::abs(s_prefix.velocity))>.001)) return false;
        if(ship){
            auto const& m=trace.motion.back();
            if(!m.thrust.free || m.wave || m.thrust.gravity!=p->m_gravity ||
               m.thrust.multiplier!=1.f || m.thrust.size!=p->m_vehicleSize ||
               m.v1!=s_prefix.velocity || MotionSample::held(p)!=int(s_prefix.down)) return false;
        }
        auto age=s_prefix.firstVisit-s_prefix.horizon;
        float target=s_prefix.estimate.y;
        if(s_frameTarget){
            target=uie::frameTarget480(s_prefix.endpoint.y,target,s_prefix.estimate.dt,
                trace.frameUs*1e-6,!layer->m_queuedButtons.empty() || engine.hasQueuedMotion(),
                p->m_isBeingSpawnedByDualPortal || p->m_touchedGravityPortal || !s_prefix.horizon);
            if(target==s_prefix.endpoint.y) return false;
        }
        auto dy=ship ? uie::shipLead(s_prefix.visitY,s_prefix.endpoint.y,target,
                                     s_prefix.velocity,age)
                     : uie::waveLead(s_prefix.visitY,s_prefix.endpoint.y,target,
                                     s_prefix.down!=s_prefix.flipped,age);
        if(dy==0) return false;
        auto* art=p->m_mainLayer;
        if(!art || art==static_cast<CCNode*>(p) || art->getParent()!=p || !art->isVisible()){
            ++gate.noArt;
            return false;
        }
        if(ship){
            // A custom vehicle outside this subtree would separate from its rider.
            CCNode* node=p->m_vehicleSprite;
            for(int i=0;node && node!=art && i<8;++i) node=node->getParent();
            if(node!=art){ ++gate.noArt;return false; }
        }
        auto tr=p->nodeToParentTransform();
        auto local=art->getPosition();
        if(!std::isfinite(local.x) || !std::isfinite(local.y)) return false;
        Ref<CCNode> keep(art);
        // A stall during render preparation can age an otherwise valid pose.
        bool priorFree=!ship && !trace.samples.empty() && !trace.samples.back().ground &&
            !trace.samples.back().edges && std::abs(trace.samples.back().vy-trace.motion.back().v0)<.001;
        auto gain=ship?s_prefix.cadenceGain:uie::waveBudget(s_prefix.cadenceGain,s_prefix.conservativeGain,
            s_prefix.visitY,s_prefix.endpoint.y,s_prefix.estimate.y,s_prefix.estimate.dt,dy,p->m_vehicleSize,
            trace.motion.back().v0,s_prefix.velocity,s_prefix.endpoint.y-s_prefix.position.y,priorFree);
        if(!ship && p->m_vehicleSize==.6f && std::abs(trace.motion.back().v0-s_prefix.velocity)<.001)
            gain=uie::miniRecovery(gain,s_prefix.cadenceGain,s_prefix.visitY,s_prefix.endpoint.y,
                s_prefix.estimate.y,s_prefix.estimate.dt,dy,s_prefix.velocity,
                s_prefix.endpoint.y-s_prefix.position.y,priorFree);
        if(s_frameTarget) dy*=gain;
        else dy=uie::drawLead(dy*gain,age,geode::utils::getInputTimestamp()-s_prefix.horizon);
        if(dy && !ship && s_mini.enabled && p->m_vehicleSize==.6f){
            auto const& c=s_prefix.clearance;
            if(!s_prefix.portal.matches(portalStamp(p),p->m_wasTeleported) ||
               p->m_isBeingSpawnedByDualPortal || p->m_touchedGravityPortal){
                ++s_mini.transfers;return false;
            }
            ++s_mini.visits;s_mini.seen+=c.seen;s_mini.ignored+=c.ignored;s_mini.overflow+=c.overflow;
            bool stale=s_prefix.uncertain || c.overflow;
            for(unsigned k=0;k<s_prefix.watchCount;++k)
                stale|=!s_prefix.watches[k].unchanged();
            if(stale){ ++s_mini.stale;return false; }
            auto limited=c.limit(dy,s_prefix.visitY-s_prefix.endpoint.y,s_prefix.estimate.y-s_prefix.endpoint.y);
            if(limited && !c.overflow && !c.ignored && (dy>0?c.rearUp:c.rearDown)<1000 &&
               (s_prefix.visitY-s_prefix.endpoint.y)*dy>=0) ++s_mini.recovered;
            if(limited && !c.overflow && !c.ignored && (dy>0?c.trailingUp:c.trailingDown)<1000 &&
               (s_prefix.visitY-s_prefix.endpoint.y)*dy>0) ++s_mini.cleared;
            if(limited && !c.overflow && !c.ignored && (dy>0?c.exitUp:c.exitDown)<1000 &&
               (s_prefix.visitY-s_prefix.endpoint.y)*dy>0){
                ++s_mini.exits;
                auto mask=dy>0?c.releaseUp:c.releaseDown;
                s_mini.teleport+=(mask&1u)!=0;
                s_mini.moving+=(mask&2u)!=0;
            }
            s_mini.limited+=limited!=dy && limited!=0;
            s_mini.skipped+=limited==0;
            dy=limited;
        }
        if(!dy || engine.generation()!=s_prefix.generation || s_restarting || !gate.ready()) return false;
        if(s_frameTarget){
            dy=uie::frameDraw480(dy,trace.frameUs*1e-6,age,
                geode::utils::getInputTimestamp()-s_prefix.horizon,
                !layer->m_queuedButtons.empty() || engine.hasQueuedMotion(),
                m_fields->recovery.ceiling);
            if(!dy) return false;
        }
        auto offset=uie::artOffset(dy,tr.a,tr.b,tr.c,tr.d);
        if(local.x+offset.x==local.x && local.y+offset.y==local.y) return false;
        gate.flipped=s_prefix.flipped;
        if(!ship){
            s_mini.checkPortal=s_mini.enabled && p->m_vehicleSize==.6f;
            if(s_mini.checkPortal) s_mini.armedPortal=s_prefix.portal;
        }
        gate.arm(s_prefix.generation,trace.tick+1,s_prefix.visitY,dy);
        {
            uie::ScopedArt<CCNode,CCPoint> restore(art,local,offset);
            GJBaseGameLayer::visit();
        }
        return true;
    }

    void resetDeathDraw(){ m_fields->deathDraw.reset(); }

    void updateDebugDraw(){
        GJBaseGameLayer::updateDebugDraw();
        if(m_playerDied && !s_restarting && s_engineLayer &&
           static_cast<GJBaseGameLayer*>(s_engineLayer)==this)
            m_fields->deathDraw.native(true,m_debugDrawNode && m_debugDrawNode->isVisible() && m_debugDrawNode->m_nBufferCount>0);
    }

    void visit() {
        // OpenTick can reach a lethal collision after the layer has
        // already built its debug geometry. Wait for the first safe visit.
        if(m_playerDied && !s_midStep && !s_restarting && !s_window.current &&
           s_engineLayer && static_cast<GJBaseGameLayer*>(s_engineLayer)==this &&
           !m_fields->deathDraw.requested && Runtime::get().isActive() &&
           isVisible() && getParent() && m_player1 && m_debugDrawNode) {
            auto* layer=PlayLayer::get();
            if(layer==s_engineLayer && !layer->m_isPaused &&
               (m_hitboxesOnDeath || uie::savedDeathHitboxes(layer))){
                bool enabled=layer->shouldDrawDebugHitboxes();
                bool trail=layer->shouldDrawHitboxTrail();
                bool stale=trail && !m_lastHitboxTrailDied;
                bool visible=m_debugDrawNode->isVisible() && m_debugDrawNode->m_nBufferCount>0;
                if(m_fields->deathDraw.claim(m_playerDied,enabled,!s_midStep && !s_restarting,visible,stale)){
                    Ref<PlayLayer> keep(layer);
                    if(trail) m_hitboxTrailDirty=true;
                    layer->updateDebugDraw();
                    if(PlayLayer::get()!=layer || s_engineLayer!=layer || !getParent()) return;
                    log::info("UIE death hitboxes refresh: visible-before={} stale-trail={} visible-after={}",
                        visible,stale,m_debugDrawNode && m_debugDrawNode->isVisible() && m_debugDrawNode->m_nBufferCount>0);
                }
            }
        }
        // Observe render traversal only. A visit does not guarantee presentation.
        if(s_prefix.estimate.valid && s_prefix.horizon && !s_prefix.firstVisit &&
           !s_midStep && static_cast<GJBaseGameLayer*>(s_prefix.layer)==this && s_prefix.generation==SubtickEngine::get().generation()){
            s_prefix.firstVisit=geode::utils::getInputTimestamp();
            auto& audit=(s_prefix.mode&1u)?s_waveAudit:s_shipAudit;
            ++audit.visits;
            auto* layer=PlayLayer::get();
            if(layer && layer==s_prefix.layer && layer->m_player1==s_prefix.player &&
               soloReady(layer,layer->m_player1) && layer->isVisible() && layer->m_player1->isVisible() &&
               form(layer->m_player1)==s_prefix.mode && layer->m_player1->m_isUpsideDown==s_prefix.flipped &&
               motionContext(layer->m_player1)==s_prefix.context){
                auto pos=layer->m_player1->getPosition();
                s_prefix.visitY=pos.y;
                s_prefix.visitValid=std::isfinite(pos.y);
                auto const& trace=uie::flight;
                if(!trace.samples.empty()){
                    auto const& prev=trace.samples.back();
                    s_prefix.continuous=prev.generation==s_prefix.generation && prev.tick==trace.tick &&
                        prev.wave==bool(s_prefix.mode&1u) && !prev.clipped && prev.flipped==s_prefix.flipped &&
                        prev.speed==s_prefix.context.speed && prev.size==s_prefix.context.size &&
                        uie::continuousPose(s_prefix.position.x,s_prefix.position.y,prev.x,prev.y);
                }
                audit.discontinuous+=!s_prefix.continuous;
                audit.displaced+=pos.x!=s_prefix.endpoint.x || pos.y!=s_prefix.endpoint.y;
            }
            audit.invalidVisit+=!s_prefix.visitValid;
            auto& gate=s_prefix.mode==2u?s_shipLead:s_lead;
            if(gate.ready() && (s_prefix.mode==1u || s_prefix.mode==2u)){
                if(s_prefix.visitValid && visitFlightArt(layer,gate)) return;
                ++gate.rejected;
            }
        }
        GJBaseGameLayer::visit();
    }
    void update(float dt) {
        if(uie::earlyWindow.owner && uie::earlyWindow.stale(static_cast<GJBaseGameLayer*>(this),uie::relayAttempt())) return;
        auto layer = PlayLayer::get();
        if(m_playerDied && !s_midStep && !s_restarting) m_fields->deathDraw.nextUpdate();
        struct EndObservation {
            PlayLayer* current;
            ~EndObservation(){if(current) uie::finishObservedFrame(current);}
        } observation{layer && static_cast<GJBaseGameLayer*>(layer)==this && !s_midStep &&
                      !s_restarting ? layer : nullptr};
        auto& runtime = Runtime::get();
        if (layer && layer == s_engineLayer && !s_restarting && !s_midStep &&
            runtime.isActive() && usesSubtickTimeline(runtime.mode()) &&
            canScheduleSubticks(this, layer)) {
            Ref<PlayLayer> keepAlive(layer);
            if (!uie::drainBeforeUpdate(layer)) return;
        }
        if (s_openTick && layer && layer==s_engineLayer && !s_restarting && !s_midStep &&
            static_cast<GJBaseGameLayer*>(layer)==this && runtime.isActive() &&
            runtime.mode()==InputMode::ExactSubtick) {
            Ref<PlayLayer> keep(layer);
            auto& engine=SubtickEngine::get();
            auto before=engine.boundary();
            auto generation=engine.generation();
            float gain=(s_lead.enabled || s_shipLead.enabled)
                ? m_fields->leadCadence.sample(generation,dt) : 1.f;
            float conservative=(s_lead.enabled || s_shipLead.enabled)?m_fields->leadCadence.conservative:1.f;
            { LayerWindow::Scope window(s_window,this); GJBaseGameLayer::update(dt); }
            if(s_frameTarget && (s_lead.enabled || s_shipLead.enabled) &&
               generation==engine.generation() && s_engineLayer==layer &&
               s_customTimelineActive && engine.boundary()>before)
                m_fields->recovery.sample(generation,engine.boundary()-before);
            if (generation==engine.generation() && engine.boundary()>before &&
                s_engineLayer==layer && s_customTimelineActive && engine.hasOpenCandidate() &&
                runtime.isActive() && runtime.mode()==InputMode::ExactSubtick &&
                PlayLayer::get()==layer && canScheduleSubticks(this,layer)){
                openTick(layer,gain,conservative);
            }
            return;
        }
        { LayerWindow::Scope window(s_window,this); GJBaseGameLayer::update(dt); }
    }

    double getModifiedDelta(float delta) {
        uie::beforeExternalDelta(this);
        auto const modifiedDelta = GJBaseGameLayer::getModifiedDelta(delta);
        auto playLayer = PlayLayer::get();
        auto& runtime = Runtime::get();

        if (playLayer && s_restarting == playLayer) return modifiedDelta;
        // A standalone delta query must still return the downstream value,
        // but cannot advance UIE clocks, observe pending edges or flush a tick.
        if (s_window.outside(static_cast<GJBaseGameLayer*>(this))) {
            ++s_extraDeltas;
            return modifiedDelta;
        }
        auto const observed=isCurrentPlayLayer(this, playLayer) ? uie::observeFrame(playLayer) : 0.;
        if (runtime.isActive() && usesSubtickTimeline(runtime.mode()) &&
            canScheduleSubticks(this, playLayer)) {
            auto& engine = SubtickEngine::get();
            s_window.frame(this);
            auto const customTimelineActive = engine.beginFrame(playLayer, modifiedDelta, observed,delta,s_prefix.layer!=nullptr);

            s_engineLayer = playLayer;
            s_fullModeArmed = true;
            s_customTimelineActive = customTimelineActive;
        } else {
            auto const wantsSubtick = runtime.isActive() && usesSubtickTimeline(runtime.mode());

            if (wantsSubtick && isCurrentPlayLayer(this, playLayer)) {
                SubtickEngine::get().resetForLayer(playLayer);
                s_engineLayer = playLayer;
                s_fullModeArmed = false;
                s_customTimelineActive = false;
            }

            applyConfiguredMode();
        }

        return modifiedDelta;
    }
};

class $modify(ClickBetweenTicksPlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) {
            return false;
        }

        SubtickEngine::get().resetForLayer(this);
        s_engineLayer = this;
        s_fullModeArmed = false;
        s_customTimelineActive = false;
        clearSplitState();
        s_prefix={};
        s_balance={};
        s_window.observed=nullptr;
        s_waveAudit={}; s_shipAudit={}; s_confirmation={};
        s_lead={};
        s_lead.enabled=false;
        s_mini={};
        s_mini.enabled=s_lead.enabled && false;
        s_shipLead={};
        s_shipLead.enabled=false;
        s_extraUpdates=s_extraRotations=s_extraDeltas=0;
        s_planned=s_used=0;
        s_frameTarget=false;
        s_covered=s_newEdge=s_extendedPlan=0;
        s_relative=true;
        log::info("UIE relative flight enabled={}",s_relative);
        s_symmetric=false;
        s_balanceEnabled=false;
        log::info("UIE flight rounding enabled={} symmetric={}",s_balanceEnabled,s_symmetric);
        s_dualClock=false;
        s_betweenSteps=false;
        s_openTick=true;
        static_cast<ClickBetweenTicksGameLayer*>(static_cast<GJBaseGameLayer*>(this))
            ->applyConfiguredMode();
        return true;
    }

    void resetLevel() {
        s_confirmation={};
        s_mini.checkPortal=false;
        s_lead.cancel();
        s_shipLead.cancel();
        s_balance={};
        if (s_prefix.layer==this) s_prefix={};
        // A nested reset belongs to the same attempt. Keep the game in charge
        // of held keys and its own queue throughout the native reset.
        if (s_restarting == this) {
            PlayLayer::resetLevel();
            return;
        }
        auto previous = s_restarting;
        s_restarting = this;
        bool tracked = uie::beforeRestart(this);
        s_firstPhysicsPending=false;
        auto& engine = SubtickEngine::get();
        engine.resetForLayer(nullptr);
        s_engineLayer = nullptr;
        s_fullModeArmed = s_customTimelineActive = false;
        clearSplitState();

        PlayLayer::resetLevel();

        s_restarting = previous;
        static_cast<ClickBetweenTicksGameLayer*>(static_cast<GJBaseGameLayer*>(this))->resetDeathDraw();
        if (tracked && !uie::afterRestart(this)) return;
        if (PlayLayer::get() != this) return;
        s_firstPhysicsPending=tracked;
        clearSplitState();
        s_engineLayer = this;
        s_fullModeArmed = s_customTimelineActive = false;
        // Arming a subtick layer already primes its timeline. Detached or
        // native layers still need the reset, without a second clock anchor.
        static_cast<ClickBetweenTicksGameLayer*>(static_cast<GJBaseGameLayer*>(this))
            ->applyConfiguredMode();
        if(!s_fullModeArmed) engine.resetForLayer(this);
        if(tracked && !previous && !s_midStep && !m_isPaused && !m_playerDied &&
           s_fullModeArmed && uie::earlyEnabled() && Runtime::get().mode()==InputMode::ExactSubtick)
            engine.stageRestart(this);
    }

    void pauseGame(bool unfocused) {
        s_confirmation={};
        s_mini.checkPortal=false;
        s_lead.cancel();
        s_shipLead.cancel();
        auto& engine=SubtickEngine::get();
        if (s_prefix.layer==this && engine.scheduledFrame()) engine.flushToVanilla(this);
        engine.resetForLayer(this);
        s_engineLayer = this;
        s_fullModeArmed = false;
        s_customTimelineActive = false;
        clearSplitState();

        PlayLayer::pauseGame(unfocused);
        static_cast<ClickBetweenTicksGameLayer*>(static_cast<GJBaseGameLayer*>(this))
            ->applyConfiguredMode();
    }

    void onQuit() {
        if(s_engineLayer==this){ s_lead.cancel();s_shipLead.cancel(); }
        if (s_prefix.layer==this) s_prefix={};
        SubtickEngine::get().resetForLayer(nullptr);
        s_engineLayer = nullptr;
        s_fullModeArmed = false;
        s_customTimelineActive = false;
        clearSplitState();
        PlayLayer::onQuit();
    }

    void onExit() {
        if(s_window.observed==static_cast<GJBaseGameLayer*>(this)){
            s_lead.cancel();
            s_shipLead.cancel();
            if(s_shipLead.enabled) log::info("UIE Ship lead: shown={} confirmed={} rejected={} cancelled={} unsupported={} blocked={}",
                s_shipLead.shown,s_shipLead.confirmed,s_shipLead.rejected,s_shipLead.cancelled,s_shipLead.noArt,s_shipLead.blocked);
            if(s_lead.enabled) log::info("UIE Wave lead: shown={} confirmed={} rejected={} cancelled={} unsupported={} blocked={}",
                s_lead.shown,s_lead.confirmed,s_lead.rejected,s_lead.cancelled,s_lead.noArt,s_lead.blocked);
            if(s_mini.enabled) log::info("UIE Mini recheck: stale={} transfers={}",s_mini.stale,s_mini.transfers);
            if(s_mini.enabled) log::info("UIE Mini clearance: visits={} seen={} ignoredRects={} overflow={} limited={} skipped={} recovered={} cleared={} exits={} teleport={} moving={}",
                s_mini.visits,s_mini.seen,s_mini.ignored,s_mini.overflow,s_mini.limited,s_mini.skipped,s_mini.recovered,s_mini.cleared,s_mini.exits,s_mini.teleport,s_mini.moving);
            if(s_waveAudit.issued || s_shipAudit.issued){
                for(auto* a:{&s_waveAudit,&s_shipAudit}){
                    log::info("UIE filtered {} rejected={} n={} worse={} overshoot={} nextN={} nextWorse={} nextOvershoot={}",
                        a==&s_waveAudit?"Wave":"Ship",a->discontinuous,a->filtered.n,a->filtered.worse,
                        a->filtered.overshoot,a->afterContact.n,a->afterContact.worse,a->afterContact.overshoot);
                    log::info("UIE visual audit {} invalid={} displaced={} n={} fullBetter={} fullWorse={} fullOvershoot={} maxOffset={} limitedBetter={} limitedWorse={} limitedOvershoot={}",
                        a==&s_waveAudit?"Wave":"Ship",a->invalidVisit,a->displaced,a->full.n,
                        a->full.better,a->full.worse,a->full.overshoot,a->full.peakOffset,
                        a->limited.better,a->limited.worse,a->limited.overshoot);
                    log::info("UIE render opportunity {} visits={} checked={} meanLeadUs={}",
                        a==&s_waveAudit?"Wave":"Ship",a->visits,a->verifiedVisits,
                        a->verifiedVisits?a->leadUs/a->verifiedVisits:0.);
                }
            }
            if(s_shipAudit.issued) log::info("UIE Ship estimate: issued={} checked={} exact={} opposite={} maxY={}",
                s_shipAudit.issued,s_shipAudit.checked,s_shipAudit.exact,s_shipAudit.wrongDirection,s_shipAudit.worst);
            if(s_waveAudit.issued) log::info("UIE Wave estimate: issued={} checked={} exact={} opposite={} maxY={}",
                s_waveAudit.issued,s_waveAudit.checked,s_waveAudit.exact,s_waveAudit.wrongDirection,s_waveAudit.worst);
            log::info("UIE outside layer: updates={} rotations={} deltas={}",s_extraUpdates,s_extraRotations,s_extraDeltas);
            log::info("UIE motion plan prepared={} used={}",s_planned,s_used);
            log::info("UIE motion window covered={} new-input={} extended={}",s_covered,s_newEdge,s_extendedPlan);
            s_window.observed=nullptr;
        }
        if (s_prefix.layer==this) s_prefix={};
        if (s_engineLayer==this) {
            // Invalidate spans held by a synchronous button callback before
            // the scene detaches. The same layer may later be reused.
            SubtickEngine::get().resetForLayer(nullptr);
            s_engineLayer=nullptr;
            s_customTimelineActive=s_fullModeArmed=false;
            clearSplitState();
        }
        PlayLayer::onExit();
    }

    void levelComplete() {
        if(s_engineLayer==this){ s_lead.cancel();s_shipLead.cancel(); }
        if (s_prefix.layer==this) s_prefix={};
        SubtickEngine::get().resetForLayer(nullptr);
        s_engineLayer = nullptr;
        s_fullModeArmed = false;
        s_customTimelineActive = false;
        clearSplitState();
        PlayLayer::levelComplete();
    }
};

class $modify(ClickBetweenTicksPlayerObject, PlayerObject) {
    void update(float stepDelta) {
        auto playLayer = PlayLayer::get();

        if (s_midStep) {
            PlayerObject::update(stepDelta);
            return;
        }

        if (s_window.outside(static_cast<GJBaseGameLayer*>(playLayer))) {
            if(this==playLayer->m_player1 || this==playLayer->m_player2) ++s_extraUpdates;
            PlayerObject::update(stepDelta);
            return;
        }

        if (playLayer && this == playLayer->m_player2 && s_skipNextPlayer2Update) {
            s_skipNextPlayer2Update = false;
            return;
        }

        if (!playLayer || this != playLayer->m_player1) {
            PlayerObject::update(stepDelta);
            return;
        }

        // Non-flight and Dual steps bypass MotionSample entirely.
        if(s_firstPhysicsPending && !s_restarting && playLayer==s_engineLayer &&
           stepDelta>0 && !playLayer->m_isPaused && !playLayer->m_playerDied && !m_isDead){
            s_firstPhysicsPending=false;
            uie::firstPhysics(playLayer);
        }
        if(uie::flight.enabled && !s_restarting && playLayer==s_engineLayer &&
           !playLayer->m_gameState.m_isDualMode && !m_isDead && (m_isShip || m_isDart)){
            auto const pos=getPosition();
            uie::flight.nextEntry(SubtickEngine::get().generation(),pos.x,pos.y,m_yVelocity);
        }
        if(s_lead.pending || s_shipLead.pending){
            auto g=SubtickEngine::get().generation();
            bool solo=uie::flight.enabled && !playLayer->m_gameState.m_isDualMode &&
                !m_isPlatformer && !m_isDead && !playLayer->m_playerDied;
            s_lead.validate(g,solo && m_isUpsideDown==s_lead.flipped && form(this)==1u);
            s_shipLead.validate(g,solo && m_isUpsideDown==s_shipLead.flipped && form(this)==2u);
        }

        s_skipNextPlayer2Update = false;
        s_player1Split = false;
        s_player2Split = false;
        s_player1ShipRotationDeferred = false;
        s_player2ShipRotationDeferred = false;

        auto& runtime = Runtime::get();
        bool const consumePrefix=s_prefix.layer && stepDelta>0.f && std::isfinite(stepDelta);
        bool const validPrefix=consumePrefix && s_prefix.layer==playLayer &&
            s_prefix.player==this && !playLayer->m_playerDied && !m_isDead;
        // Move-construct Geode refs so watched objects stay alive without
        // retain/release traffic before resuming the physical segment.
        Prefix resume=validPrefix ? std::move(s_prefix) : Prefix{};
        if(consumePrefix) s_prefix={};
        float prefix=resume.elapsed>0 ? std::min(resume.elapsed,stepDelta) : 0.f;
        bool continuing=prefix>0 && stepDelta==.25f && !playLayer->m_gameState.m_isDualMode &&
            runtime.isActive() && runtime.mode()==InputMode::ExactSubtick &&
            s_engineLayer==playLayer && s_customTimelineActive;
        if (prefix>0 && !continuing) {
            auto& fallback=SubtickEngine::get();
            if (resume.dispatched) fallback.resumeOpen(false);
            resume.dispatched=false;
            if (s_customTimelineActive && s_engineLayer==playLayer) {
                fallback.flushToVanilla(playLayer);
                s_customTimelineActive=s_fullModeArmed=false;
            }
            if (resume.elapsed>prefix) {
                resume.elapsed-=prefix;
                s_prefix=resume;
            }
            if (stepDelta>prefix) PlayerObject::update(stepDelta-prefix);
            return;
        }
        if (!runtime.isActive() || !usesSubtickTimeline(runtime.mode()) ||
            s_engineLayer != playLayer || !s_customTimelineActive) {
            // Observe the original update exactly once. Never label an active
            // scheduler fallback, split external step or mode transition as vanilla.
            auto& trace=uie::flight;
            if(trace.enabled && !runtime.isActive() && !s_restarting && playLayer==s_engineLayer &&
               !playLayer->m_isPaused && !playLayer->m_playerDied && !m_isDead){
                auto gen=SubtickEngine::get().generation();
                auto const tick=++trace.tick;
                trace.clearTick();
                auto const source=runtime.hasConflict()?uie::FlightTrace::Source::External:
                    uie::FlightTrace::Source::Native;
                if(stepDelta==.25f && playLayer->m_gameState.m_timeWarp==1.f &&
                   !playLayer->m_gameState.m_isDualMode && !m_isPlatformer && (m_isShip||m_isDart)){
                    MotionSample sample(playLayer,this);
                    PlayerObject::update(stepDelta);
                    if(!trace.enabled || trace.tick!=tick || gen!=SubtickEngine::get().generation() ||
                       s_engineLayer!=playLayer || PlayLayer::get()!=playLayer ||
                       playLayer->m_player1!=this || playLayer->m_playerDied || m_isDead ||
                       playLayer->m_gameState.m_isDualMode || playLayer->m_gameState.m_timeWarp!=1.f ||
                       runtime.isActive() || sample.mode!=form(this) || sample.flipped!=m_isUpsideDown) return;
                    sample.finish(this,stepDelta);
                    auto pos=getPosition();
                    trace.append(gen,m_yVelocity,pos.x,pos.y,m_playerSpeed,1.f/240,m_isDart,
                        m_isUpsideDown,m_isOnGround,m_vehicleSize,m_gravity,m_gravityMod,source);
                    trace.clearTick();
                    return;
                }
            }
            PlayerObject::update(stepDelta);
            return;
        }

        auto& engine = SubtickEngine::get();
        if (playLayer->m_playerDied) {
            engine.abortForDeath(playLayer);
            clearSplitState();
            s_customTimelineActive = s_fullModeArmed = false;
            PlayerObject::update(stepDelta);
            return;
        }
        bool transfer=s_betweenSteps && s_openTick && !s_restarting && !s_midStep &&
            !continuing && stepDelta==.25f && runtime.mode()==InputMode::ExactSubtick &&
            playLayer->getParent() && soloReady(playLayer,this,false);
        if (!engine.beginTick(playLayer, stepDelta, transfer, continuing && resume.dispatched)) {
            s_fullModeArmed = false;
            s_customTimelineActive = false;
            if (continuing && resume.dispatched) engine.resumeOpen(false);
            PlayerObject::update(stepDelta-prefix);
            return;
        }

        // A callback can synchronously restart or leave the level, invalidating
        // the scheduled inputs even if the PlayLayer address stays the same.
        auto const generation = engine.generation();
        auto const inputs = engine.peekStepInputs();
        if(continuing && resume.remainder.duration>0 && !inputs.empty()){
            ++s_newEdge;
            resume.remainder={};
        }
        if (continuing) {
            if (resume.dispatched) engine.resumeOpen(true);
            s_player1ShipRotationDeferred=resume.deferredShip;
        }
        if (s_balance.owner && (!s_balance.matches(this,generation,form(this)) ||
            playLayer->m_gameState.m_isDualMode || continuing || !MotionSample::freeFlight(this))) s_balance={};
        if (inputs.empty() && !continuing) {
            MotionSample sample(playLayer,this);
            PlayerObject::update(stepDelta);
            if (generation != engine.generation()) return;
            sample.finish(this,stepDelta);
            // Do not carry rounding residuals across a transition on an idle tick.
            if(s_balance.owner && (!s_balance.matches(this,generation,form(this)) ||
                !MotionSample::freeFlight(this) || !soloReady(playLayer,this,false))) s_balance={};
            if (playLayer->m_playerDied) {
                engine.abortForDeath(playLayer);
                clearSplitState();
                s_customTimelineActive = s_fullModeArmed = false;
                return;
            }
            if (!engine.commitStepInputs()) {
                engine.flushToVanilla(playLayer);
                s_fullModeArmed = false;
                s_customTimelineActive = false;
            }
            return;
        }

        auto player2 = playLayer->m_gameState.m_isDualMode ? playLayer->m_player2 : nullptr;
        // Contact restoration only runs on the first segment of a fresh tick.
        Contact firstContact(continuing ? nullptr : this), secondContact(player2);

        s_player1Position = continuing ? resume.position : getPosition();
        if (player2) {
            s_player2Position = player2->getPosition();
        }

        auto const inputMode = continuing ? InputMode::ExactSubtick : runtime.mode();
        // Ordered events at fraction zero need no intermediate physics or rotation.
        bool const independent = player2 && playLayer->m_levelSettings &&
            playLayer->m_levelSettings->m_twoPlayerMode && !m_isPlatformer && !player2->m_isPlatformer;
        // A resumed prefix is necessarily solo ExactSubtick. Its remaining
        // segment must run even when the queue is empty.
        auto const plan = continuing ? wayago::cbt::detail::MovementPlan{true,false}
            : wayago::cbt::detail::movementPlan(inputs,independent,false,
            shouldSplitPlayer(this,inputMode),shouldSplitPlayer(player2,inputMode));
        s_player1Split=plan.first;
        s_player2Split=plan.second;

        auto const splitTick = s_player1Split || s_player2Split;
        bool player2Advanced = false;

        auto stop = [&] {
            if (generation != engine.generation() || s_engineLayer != playLayer) {
                if (s_midStep) clearSplitState();
                return true;
            }
            if (playLayer->m_playerDied) {
                engine.abortForDeath(playLayer);
                clearSplitState();
                s_fullModeArmed = s_customTimelineActive = false;
                s_skipNextPlayer2Update = player2Advanced;
                return true;
            }
            if (player2 && (!playLayer->m_gameState.m_isDualMode || player2 != playLayer->m_player2)) {
                player2 = nullptr;
                player2Advanced = false;
                s_player2Split = s_player2ShipRotationDeferred = false;
            }
            return false;
        };

        float elapsedDelta = prefix;
        using namespace wayago::cbt::detail;
        bool const separate=s_dualClock && inputMode==InputMode::ExactSubtick &&
            stepDelta==.25f && playLayer->m_gameState.m_timeWarp==1.f &&
            separateDual(inputs,independent,continuing,plan) &&
            !m_isOnSlope && !player2->m_isOnSlope && !m_isDashing && !player2->m_isDashing;
        bool const relative=s_relative && !player2 && stepDelta==.25f &&
            inputMode==InputMode::ExactSubtick && (m_isShip || m_isDart) &&
            !m_isPlatformer && playLayer->m_gameState.m_timeWarp==1.f &&
            (!continuing || resume.relative.previous>0);
        auto finishFirst=[&](float finalDelta){
            if (!s_player1Split || finalDelta>0.f) {
                MotionSample finalSample(playLayer,this);
                PlayerObject::update(s_player1Split ? finalDelta : stepDelta);
                if (stop()) return false;
                finalSample.finish(this,s_player1Split ? finalDelta : stepDelta);
                if(continuing && resume.estimate.valid && resume.horizon && inputs.empty() &&
                   resume.generation==generation && (m_isDart || m_isShip) && resume.mode==form(this) && !player2 && s_player1Split &&
                   resume.flipped==m_isUpsideDown && resume.context==motionContext(this))
                {
                    auto& audit=m_isDart?s_waveAudit:s_shipAudit;
                    auto checked=audit.checked;
                    audit.observe(resume.estimate,resume.endpoint.y,getPosition().y,finalDelta);
                    if(audit.checked!=checked && resume.firstVisit>0 && finalSample.beginMotion>resume.firstVisit){
                        if(resume.visitValid){
                            float actual=getPosition().y;
                            audit.full.add(resume.visitY,resume.estimate.y,actual,1.e30);
                            audit.limited.add(resume.visitY,resume.estimate.y,actual,.25);
                            if(resume.continuous){
                                audit.filtered.add(resume.visitY,resume.estimate.y,actual,.25);
                                s_confirmation={generation,uie::flight.tick+1,resume.visitY,resume.estimate.y,bool(m_isDart),true};
                            }
                        }
                        ++audit.verifiedVisits;
                        audit.leadUs+=(finalSample.beginMotion-resume.firstVisit)*1e6;
                    }
                }
            }
            return true;
        };
        // At the native tick boundary an unchanged solo plan needs no
        // contact snapshots, event iteration or rounding-balance setup.
        if(continuing && resume.dispatched && inputs.empty() && !player2 &&
           (m_isShip || m_isDart) && !s_balance.owner && resume.remainder.duration>0 &&
           resume.mode==form(this) && resume.context==motionContext(this) &&
           resume.flipped==m_isUpsideDown && stableFlightPortal(this,resume.portal)){
            float rest=resume.remainder.resolve(prefix,resume.relative,relative,true,
                                                resume.generation==generation);
            if(rest>0){
                ++s_used;
                s_fullStepDelta=stepDelta;
                s_midStep=true;
                s_secondRotationDelta=stepDelta-prefix;
                s_finalRotationDelta=rest;
                if(!finishFirst(rest)) return;
                s_midStep=false;
                if(engine.commitStepInputs()) engine.recordSplitTick();
                else {
                    engine.flushToVanilla(playLayer);
                    s_fullModeArmed=s_customTimelineActive=false;
                }
                return;
            }
        }
        auto intervals=resume.relative;
        bool balance=!relative && s_balanceEnabled && !continuing && !player2 && stepDelta==.25f &&
            inputMode==InputMode::ExactSubtick && (m_isShip || m_isDart) &&
            soloReady(playLayer,this) && MotionSample::freeFlight(this) &&
            inputs.size()<=2 && !inputs.empty() && inputs.front().fraction>0 &&
            std::all_of(inputs.begin(),inputs.end(),[](auto const& e){
                return e.input.button==1 && !e.input.player2;
            });
        FlightBalance local;
        if(balance){
            local=s_balance;
            local.owner=this;
            local.generation=generation;
            local.context=motionContext(this);
            local.mode=form(this);
            local.flipped=m_isUpsideDown;
            local.clock.begin();
        }
        // Publish the residual only after successful commit of this step.
        if(s_balance.owner) s_balance={};
        auto balancedDelta=[&](double exact,float target,float original){
            if(!balance) return original;
            if(!local.matches(this,generation,form(this)) || !soloReady(playLayer,this) ||
               !MotionSample::freeFlight(this)){
                balance=false;
                return original;
            }
            return local.clock.part(exact,target,original,MotionSample::held(this)>0,s_symmetric);
        };
        MovementClock movement{prefix,prefix};
        s_fullStepDelta = stepDelta;
        s_midStep = true;

        auto advancePlayer = [this](PlayerObject* player, float segmentDelta) {
            if (!player || segmentDelta <= 0.0f) {
                return;
            }

            if (player == this) {
                PlayerObject::update(segmentDelta);
            } else {
                player->update(segmentDelta);
            }
        };

        std::size_t inputIndex = 0;
        while (inputIndex < inputs.size()) {
            // Round absolute boundaries once so rapid edges cannot accumulate
            // rounding error across all the preceding segments.
            double exactEnd=stepDelta * (inputMode == InputMode::ExactSubtick ? engine.mapFraction(inputs[inputIndex].fraction) : inputs[inputIndex].fraction);
            auto const target=std::clamp(static_cast<float>(exactEnd),elapsedDelta,stepDelta);
            auto owners=separate && player2 ? movement.owners(inputs.subspan(inputIndex)) : MovementPlan{true,true};

            if (s_player1Split && owners.first && MovementClock::needsMotion(movement.first,target)) {
                bool firstSegment=!continuing && movement.first==0.f;
                float segmentDelta=balancedDelta(exactEnd,target,MovementClock::advance(movement.first,target));
                if(relative) segmentDelta=intervals.advance(exactEnd*4.,segmentDelta);
                MotionSample sample(playLayer,this);
                if (firstSegment) firstContact.beforeMove(this);
                advancePlayer(this, segmentDelta);
                if (stop()) return;
                sample.finish(this,segmentDelta);
                if (firstSegment) firstContact.restore(this);
                bool contact=false;
                if (!finishIntermediateSegment(playLayer, this, segmentDelta, stepDelta, stop,
                                               balance ? &contact : nullptr)) return;
                if(contact) balance=false;
            }

            if (s_player2Split && owners.second && MovementClock::needsMotion(movement.second,target)) {
                bool firstSegment=!continuing && movement.second==0.f;
                float segmentDelta=MovementClock::advance(movement.second,target);
                if (firstSegment) secondContact.beforeMove(player2);
                advancePlayer(player2, segmentDelta);
                player2Advanced |= segmentDelta > 0.0f;
                if (stop()) return;
                if (player2 && segmentDelta > 0.0f) {
                    if (firstSegment) secondContact.restore(player2);
                    bool interrupted = false;
                    auto stopSecond = [&] {
                        interrupted = stop();
                        return interrupted || !player2;
                    };
                    finishIntermediateSegment(playLayer, player2, segmentDelta, stepDelta, stopSecond);
                    if (interrupted) return;
                }
            }

            elapsedDelta = target;

            auto const groupFraction = inputs[inputIndex].fraction;
            do {
                auto const input = inputs[inputIndex].input;
                bool const watchButton=uie::flight.enabled && !player2 && m_isShip &&
                    input.button==1 && !input.player2;
                double const beforeButton=m_yVelocity;
                if(input.timestamp==0 && input.button==1 && !input.player2){
                    UntimedCallback marker(static_cast<GJBaseGameLayer*>(playLayer),input.push);
                    playLayer->handleButton(input.push, input.button, true);
                } else playLayer->handleButton(input.push, input.button, !input.player2);
                if (stop()) return;
                // A native impulse starts a new motion interval. Keep its exact
                // velocity and discard residuals from the preceding free flight.
                if(balance && buttonImpulse(beforeButton,m_yVelocity)) balance=false;
                if(watchButton && playLayer->m_player1==this && m_isShip)
                    uie::flight.button(beforeButton,m_yVelocity);
                if(uie::flight.enabled && !player2 && (input.player2 || input.button!=1)){
                    ++uie::flight.otherCount;
                    uie::flight.otherDv+=m_yVelocity-beforeButton;
                }
                if(uie::flight.enabled && input.button==1 && !input.player2 && relative) uie::flight.exactPhase=exactEnd*4.;
                engine.recordInputApplied(input, groupFraction, double(target) / stepDelta, inputMode == InputMode::ExactSubtick);
                if (!input.player2 && input.button == 1) uie::relayApplied(input.timestamp, input.push);
                ++inputIndex;
            } while (inputIndex < inputs.size() && inputs[inputIndex].fraction == groupFraction);


        }

        float finalDelta=balancedDelta(stepDelta,stepDelta,MovementClock::advance(movement.first,stepDelta));
        if(relative) finalDelta=intervals.advance(1.,finalDelta);
        auto const finalSecond=MovementClock::advance(movement.second,stepDelta);
        s_secondRotationDelta=finalSecond;
        s_finalRotationDelta=finalDelta;
        if(!finishFirst(finalDelta)) return;
        if (player2 && playLayer->m_gameState.m_isDualMode && player2 == playLayer->m_player2) {
            if (s_player2Split) {
                advancePlayer(player2, finalSecond);
            } else {
                player2->update(stepDelta);
            }
            player2Advanced = true;
            if (stop()) return;
            s_skipNextPlayer2Update = player2 != nullptr;
        }

        s_midStep = false;
        if (engine.commitStepInputs()) {
            if(balance && local.matches(this,engine.generation(),form(this)) &&
               MotionSample::freeFlight(this) && soloReady(playLayer,this)) s_balance=local;
            if (splitTick) {
                engine.recordSplitTick();
            }
        } else {
            engine.flushToVanilla(playLayer);
            s_fullModeArmed = false;
            s_customTimelineActive = false;
        }
    }

    void updateRotation(float delta) {
        auto playLayer = PlayLayer::get();

        if (s_midStep) {
            PlayerObject::updateRotation(delta);
            return;
        }

        if (s_window.outside(static_cast<GJBaseGameLayer*>(playLayer))) {
            if(this==playLayer->m_player1 || this==playLayer->m_player2) ++s_extraRotations;
            PlayerObject::updateRotation(delta);
            return;
        }
        bool const first = playLayer && this == playLayer->m_player1 && s_player1Split;
        bool const second = playLayer && this == playLayer->m_player2 && s_player2Split;
        if ((first || second) && playLayer == s_engineLayer && !playLayer->m_playerDied) {
            // Keep the final segment for rotation math. Only restore full tick
            // history if the game and downstream hooks left it untouched.
            auto const before = m_lastPosition;
            auto const generation = SubtickEngine::get().generation();
            s_replayingShipRotation = true;
            PlayerObject::updateRotation(first ? s_finalRotationDelta : s_secondRotationDelta);
            s_replayingShipRotation = false;
            if (generation == SubtickEngine::get().generation()) {
                if (!playLayer->m_playerDied && before.x == m_lastPosition.x && before.y == m_lastPosition.y)
                    m_lastPosition = first ? s_player1Position : s_player2Position;
                if (first) s_player1Split = false;
                else s_player2Split = false;
            }
            return;
        }

        PlayerObject::updateRotation(delta);
    }

    void updateShipRotation(float delta) {
        auto playLayer = PlayLayer::get();

        // Ship interpolation is not associative, so replay it once with the full
        // step dt.
        if (s_midStep && !s_replayingShipRotation && playLayer) {
            if (this == playLayer->m_player1 && s_player1Split) {
                s_player1ShipRotationDeferred = true;
                return;
            }
            if (this == playLayer->m_player2 && s_player2Split) {
                s_player2ShipRotationDeferred = true;
                return;
            }
        }

        if (s_replayingShipRotation && playLayer) {
            if (this == playLayer->m_player1 && s_player1ShipRotationDeferred) {
                s_player1ShipRotationDeferred = false;
                PlayerObject::updateShipRotation(s_fullStepDelta);
                return;
            }
            if (this == playLayer->m_player2 && s_player2ShipRotationDeferred) {
                s_player2ShipRotationDeferred = false;
                PlayerObject::updateShipRotation(s_fullStepDelta);
                return;
            }
        }

        PlayerObject::updateShipRotation(delta);
    }
};

namespace wayago::cbt::detail {
    void refreshCurrentLayer() {
        if (auto layer = GJBaseGameLayer::get()) {
            static_cast<ClickBetweenTicksGameLayer*>(layer)->applyConfiguredMode();
        }
    }
} // namespace wayago::cbt::detail

// Keep scheduler hooks reachable in optimized MSVC builds.
namespace {
    geode::modifier::ModifyDerive<UIEEarlyRelay, GJBaseGameLayer> earlyRegistration;
    geode::modifier::ModifyDerive<ClickBetweenTicksGameLayer, GJBaseGameLayer> gameLayerRegistration;
    geode::modifier::ModifyDerive<ClickBetweenTicksPlayLayer, PlayLayer> playLayerRegistration;
    geode::modifier::ModifyDerive<ClickBetweenTicksPlayerObject, PlayerObject> playerObjectRegistration;
}
