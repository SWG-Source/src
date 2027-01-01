#include "serverGame/FirstServerGame.h"
#include "OutpostFlightFeed.h"

#include "serverGame/Client.h"
#include "serverGame/ConnectionServerConnection.h"
#include "serverGame/CreatureObject.h"
#include "serverGame/Pvp.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipObject.h"
#include "serverScript/GameScriptObject.h"
#include "serverScript/JavaLibrary.h"
#include "serverScript/ScriptParameters.h"
#include "serverUtility/ServerClock.h"
#include "sharedCollision/CollisionProperty.h"
#include "sharedCollision/CollisionWorld.h"
#include "sharedCollision/Extent.h"
#include "sharedCollision/SpatialDatabase.h"
#include "sharedGame/ShipChassisSlotType.h"
#include "sharedMath/MultiShape.h"
#include "sharedMath/Transform.h"
#include "sharedObject/CellProperty.h"
#include "sharedObject/NetworkIdManager.h"
#include "sharedFoundation/NetworkIdArchive.h"
#include "sharedMathArchive/VectorArchive.h"
#include "sharedNetworkMessages/GenericValueTypeMessage.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <vector>

namespace
{
    using Serial = std::int64_t;

    ServerObject * live(NetworkId const & id)
    {
        Object * const o = id.isValid() ? NetworkIdManager::getObjectById(id) : nullptr;
        ServerObject * const current = o ? o->asServerObject() : nullptr;
        return current && current->isAuthoritative() && current->isInWorld() && !current->getKill()
            ? current : nullptr;
    }

    ShipObject * shipAt(NetworkId const & id)
    {
        ServerObject * const object = live(id);
        ShipObject * const ship = object ? object->asShipObject() : nullptr;
        return ship && ship->getCurrentChassisHitPoints() > 0.f ? ship : nullptr;
    }

    bool available(ServerObject const & owner, char const * name, char const * selector)
    {
        GameScriptObject const * const scripts = owner.getScriptObject();
        return GameScriptObject::isScriptingEnabled() && !GameScriptObject::isScriptingPaused()
            && scripts && scripts->hasScript(name) && owner.getObjVars().hasItem(selector);
    }

    // The clock seeds opaque server-local IDs. It is never used for motion,
    // sensor age or the offer deadline. Never reissue an exhausted ID.
    Serial nextIdentity()
    {
        static Serial counter = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        return counter > 0 && counter < std::numeric_limits<Serial>::max() ? ++counter : 0;
    }

    // A positive observation requires a live, powered pilot station and the
    // target's actual replication subscription to this pilot. A look-at ID
    // alone supplies neither. A physical obstacle ends the observation.
    bool clearSight(ShipObject const & source, ShipObject const & other)
    {
        Vector const from = source.findPosition_w();
        Vector const to = other.findPosition_w();
        if (!(from.magnitudeBetweenSquared(to) > 0.f))
            return false;
        ColliderList obstacles;
        Capsule const ray(Sphere(from,0.f),to-from);
        CollisionWorld::getDatabase()->queryFor(static_cast<int>(SpatialDatabase::Q_Physicals),
            CellProperty::getWorldCellProperty(),true,ray,obstacles);
        for (auto const * item : obstacles)
        {
            if (!item)
                return false;
            Object const & body = item->getOwner();
            if (&body == &source || &body == &other || body.getKill())
                continue;
            BaseExtent const * const extent = item->getExtent_l();
            float fraction = 0.f;
            if (!extent || extent->intersect(body.rotateTranslate_w2o(from), body.rotateTranslate_w2o(to),
                nullptr, &fraction))
                return false;
        }
        return true;
    }

    bool observes(ShipObject const & ship, CreatureObject & pilot, ShipObject const & target)
    {
        Client * const client = pilot.getClient();
        if (!client || !pilot.isAuthoritative() || pilot.getKill() || !pilot.isInWorld()
            || ship.getPilot()!=&pilot || pilot.getPilotedShip()!=&ship
            || !target.getObservers().count(client) || !target.isVisibleOnClient(*client))
            return false;
        for (int slot : {ShipChassisSlotType::SCST_reactor, ShipChassisSlotType::SCST_bridge,
                ShipChassisSlotType::SCST_targeting_station})
            if (ship.isSlotInstalled(slot) && !ship.isComponentFunctional(slot))
                return false;
        return Pvp::canAttack(ship,target) && clearSight(ship,target);
    }

    struct Track
    {
        NetworkId pilot;
        NetworkId hull;
        Serial source = 0;
        Serial track = 0;
        Serial sequence = 0;

        bool read(ShipObject const & target, int range, bool opening)
        {
            ServerObject * const owner = live(pilot);
            CreatureObject * const person = owner ? owner->asCreatureObject() : nullptr;
            ShipObject * const ship = person ? person->getPilotedShip() : nullptr;
            if (!person || !ship || !available(*person,"outpost.personal.wingman","outpost.personalWingman")
                || shipAt(ship->getNetworkId())!=ship || (!opening && ship->getNetworkId()!=hull)
                || !(ship->findPosition_w().magnitudeBetween(target.findPosition_w()) <= static_cast<float>(range))
                || !observes(*ship,*person,target) || sequence==std::numeric_limits<Serial>::max())
                return false;
            if (opening)
            {
                hull=ship->getNetworkId();
                source=nextIdentity();
                track=nextIdentity();
            }
            ++sequence;
            return source>0 && track>0;
        }
    };

    struct Pair
    {
        Track receiver;
        Track sender;
        NetworkId target;
        Serial token = 0;
        unsigned int opened = 0;
        unsigned int lifetime = 0;
        unsigned int frame = 0;
        int range = 0;

        bool read(unsigned int now, unsigned int current, bool opening)
        {
            ShipObject * const enemy=shipAt(target);
            if (!ServerWorld::isSpaceScene() || !enemy || now==0 || now<opened || now-opened>=lifetime
                || (!opening && current-frame>1u)
                || !sender.read(*enemy,range,opening) || !receiver.read(*enemy,range,opening)
                || receiver.hull==sender.hull || target==sender.hull || target==receiver.hull)
                return false;
            ShipObject * const lead = shipAt(sender.hull);
            ShipObject * const wing = shipAt(receiver.hull);
            if (!lead || !wing || lead->getPilotLookAtTarget()!=target || !lead->getPilot()->getGroup()
                || lead->getPilot()->getGroup()!=wing->getPilot()->getGroup())
                return false;
            frame=current;
            return true;
        }
    };

    struct Tracking
    {
        std::map<NetworkId, Pair> pairs;
        std::map<NetworkId, std::set<NetworkId> > involved;

        void close(NetworkId receiver)
        {
            auto it = pairs.find(receiver);
            if (it==pairs.end())
                return;
            auto const & p = it->second;
            for (auto const & id : {p.sender.hull, p.receiver.hull, p.target})
            {
                auto slot=involved.find(id);
                if (slot!=involved.end() && slot->second.erase(receiver) && slot->second.empty())
                    involved.erase(slot);
            }
            pairs.erase(it);
        }

        void invalidate(NetworkId const & id, Client const * lost, bool focus)
        {
            auto it=involved.find(id);
            if (it==involved.end())
                return;
            auto const audience=it->second;
            for (auto const & key : audience)
            {
                auto pair=pairs.find(key);
                if (pair==pairs.end())
                    continue;
                Pair const & p=pair->second;
                if (focus && id!=p.sender.hull)
                    continue;
                if (lost)
                {
                    if (p.target!=id)
                        continue;
                    ServerObject * const from=live(p.sender.pilot);
                    ServerObject * const to=live(p.receiver.pilot);
                    if (from && to && from->getClient()!=lost && to->getClient()!=lost)
                        continue;
                }
                close(key);
            }
        }
    };

    Tracking & tracks()
    {
        static Tracking subscriptions;
        return subscriptions;
    }
}

bool OutpostFlightFeed::contact(NetworkId const & recipient, NetworkId const & leader,
    NetworkId const & target, Serial ticket, int mode, int seconds, int range, Serial (&out)[11])
{
    Tracking & service=tracks();
    unsigned int const now=ServerClock::getInstance().getGameTimeSeconds();
    unsigned int const frame=ServerClock::getInstance().getServerFrame();
    if (mode==1)
    {
        if (ticket || recipient==leader || seconds<1 || seconds>60 || range<1 || range>100000)
            return false;
        Pair p;
        p.receiver.pilot=recipient;
        p.sender.pilot=leader;
        p.target=target;
        p.token=nextIdentity();
        p.opened=now;
        p.lifetime=static_cast<unsigned int>(seconds);
        p.range=range;
        if (!p.token || !p.read(now,frame,true))
            return false;
        service.close(recipient);
        service.pairs.emplace(recipient,p);
        for (auto const & id : {p.sender.hull,p.receiver.hull,target})
            service.involved[id].insert(recipient);
        ticket=p.token;
    }
    auto it=service.pairs.find(recipient);
    if (it==service.pairs.end() || it->second.token!=ticket || it->second.sender.pilot!=leader
        || it->second.target!=target)
        return false;
    if (!mode)
    {
        service.close(recipient);
        return true;
    }
    Pair & p=it->second;
    if (mode!=1 && (mode!=2 || !p.read(now,frame,false)))
    {
        service.close(recipient);
        return false;
    }
    out[0]=p.token;
    out[1]=now;
    out[2]=p.receiver.hull.getValue();
    out[3]=p.receiver.source;
    out[4]=p.receiver.track;
    out[5]=p.receiver.sequence;
    out[6]=p.sender.hull.getValue();
    out[7]=p.sender.source;
    out[8]=p.sender.track;
    out[9]=p.sender.sequence;
    out[10]=p.opened;
    return true;
}

namespace
{
    char const * const cannonScript="outpost.motion.cannon";
    char const * const cannonSelector="outpost.motion.M431";
    struct Cannon
    {
        int station = -1;
        NetworkId pilot;
        NetworkId target;
        bool reset = true;
        bool visible = false;
        bool introduced = false;
    };

    using Mounts=std::map<NetworkId,Cannon>;
    Mounts & mounts()
    {
        static Mounts all;
        return all;
    }

    // Losing one observer should not require visiting every registered
    // ship in the zone. Store identities, never pointers to retired clients.
    using Audience = std::map<NetworkId,std::set<NetworkId> >;
    Audience & viewers()
    {
        static Audience byTarget;
        return byTarget;
    }

    void watch(NetworkId const & id, Cannon & c, NetworkId const & target)
    {
        auto old=viewers().find(c.target);
        if (old!=viewers().end() && old->second.erase(id) && old->second.empty())
            viewers().erase(old);
        c.target=target;
        if (target.isValid())
            viewers()[target].insert(id);
    }

    CreatureObject * pilotAt(NetworkId const & id)
    {
        ServerObject * const object=live(id);
        return object ? object->asCreatureObject() : nullptr;
    }

    // Clock, address, target and component identity travel with the actual
    // solution. A dropped, delayed or stale solution cannot extend its own age.
    bool picture(NetworkId const & id, Cannon & c, uint32 crc, int ttl, Vector const & point)
    {
        CreatureObject * const pilot=pilotAt(c.pilot);
        Client * const client=pilot ? pilot->getClient() : nullptr;
        if (!client || !client->getConnection())
            return false;
        auto const stamp=static_cast<uint32>(client->getConnection()->getSyncStampLong());
        NetworkId const target=ttl>0 ? c.target : NetworkId::cms_invalid;
        auto payload=std::make_pair(std::make_pair(id,target),
            std::make_pair(std::make_pair(c.station,crc),std::make_pair(std::make_pair(stamp,ttl),point)));
        GenericValueTypeMessage<decltype(payload)> packet("OutpostCannonV1",payload);
        // Order retirement and the first announcement with the samples. Let
        // the receiving clock discard a cue delayed behind reliable traffic.
        client->send(packet,true);
        c.introduced=ttl>=0;
        c.visible=ttl>0;
        return true;
    }

    void retire(NetworkId const & id, Cannon & c)
    {
        if (c.introduced)
            picture(id,c,0,-1,Vector::zero);
        c.pilot=NetworkId::cms_invalid;
        watch(id,c,NetworkId::cms_invalid);
        c.visible=c.introduced=false;
        c.reset=true;
    }

    void invalidateCannon(NetworkId const & id, Cannon & c)
    {
        c.reset=true;
        if (c.visible)
            picture(id,c,0,0,Vector::zero);
    }

    void targetGone(NetworkId const & id, Client const * observer)
    {
        auto target=viewers().find(id);
        if (target==viewers().end())
            return;
        for (auto const & source : target->second)
        {
            auto mount=mounts().find(source);
            if (mount==mounts().end())
                continue;
            Cannon & c=mount->second;
            CreatureObject * const person=pilotAt(c.pilot);
            if (!observer || !person || person->getClient()==observer)
                invalidateCannon(source,c);
        }
    }

    void aim(ShipObject & owner, Cannon & c)
    {
        NetworkId const & id=owner.getNetworkId();
        CreatureObject * const pilot=owner.getPilot();
        if (!pilot || !pilot->getClient() || !pilot->getClient()->getConnection())
        {
            retire(id,c);
            return;
        }
        if (c.pilot!=pilot->getNetworkId())
        {
            retire(id,c);
            c.pilot=pilot->getNetworkId();
        }
        NetworkId const & focus=owner.getPilotLookAtTarget();
        if (focus!=c.target)
        {
            c.reset=true;
            watch(id,c,focus);
        }
        auto const frame=ServerClock::getInstance().getServerFrame();
        ShipObject * const target=shipAt(focus);
        JavaLibrary * const java=JavaLibrary::instance();
        if (java && target && target!=&owner && !owner.isBeamWeapon(c.station) && !owner.isTurret(c.station)
            && observes(owner,*pilot,*target)
            && available(owner,cannonScript,cannonSelector))
        {
            // JavaLibrary pools a single modifiable_float. The supported
            // modifiable int array returns all three IEEE-754 coordinates
            // with the age and component in one acknowledged observation.
            std::vector<int> initial(6,0);
            ScriptParams args;
            args.addParam(initial);
            args.addParam(focus);
            args.addParam(c.reset?1:0);
            args.addParam(c.station);
            int const ok=java->runScript(id,cannonScript,"outpostCannonFrame","i*[Oii",args);
            auto const & reply=args.getIntArrayParam(0);
            if (ok==SCRIPT_CONTINUE && reply.size()==6 && reply[0]==431 && reply[1]>=0
                && frame==ServerClock::getInstance().getServerFrame())
            {
                c.reset=false;
                int const remaining=reply[1];
                int const slot=ShipChassisSlotType::SCST_weapon_first+c.station;
                uint32 const crc=static_cast<uint32>(reply[2]);
                float xyz[3];
                static_assert(sizeof(float)==sizeof(int),"Expected 32-bit Java words");
                std::memcpy(xyz,reply.data()+3,sizeof(xyz));
                Vector const point(xyz[0],xyz[1],xyz[2]);
                if (remaining>0 && crc && crc==owner.getComponentCrc(slot) && owner.isComponentFunctional(slot)
                    && std::isfinite(point.x) && std::isfinite(point.y) && std::isfinite(point.z))
                {
                    picture(id,c,crc,remaining,point);
                    return;
                }
            }
            else
                c.reset=true;
        }
        else
            c.reset=true;
        if (!c.introduced || c.visible)
            picture(id,c,0,0,Vector::zero);
    }
}

bool OutpostFlightFeed::mountCannon(NetworkId const & id, int station)
{
    if (station < -1 || station>=ShipChassisSlotType::cms_numWeaponIndices)
        return false;
    auto existing=mounts().find(id);
    if (existing!=mounts().end())
    {
        retire(id,existing->second);
        mounts().erase(existing);
    }
    if (station==-1)
        return true;
    Object * const object=NetworkIdManager::getObjectById(id);
    ServerObject * const owner=object ? object->asServerObject() : nullptr;
    // An initializing ship may not have entered the world yet.
    if (!owner || !owner->isAuthoritative() || !owner->asShipObject() || owner->getKill()
        || !owner->getObjVars().hasItem(cannonSelector))
        return false;
    mounts()[id].station=station;
    return true;
}

void OutpostFlightFeed::sourceChanged(NetworkId const & id)
{
    tracks().invalidate(id,nullptr,false);
    auto it=mounts().find(id);
    if (it!=mounts().end())
        invalidateCannon(id,it->second);
    targetGone(id,nullptr);
}

void OutpostFlightFeed::focusChanged(NetworkId const & id)
{
    tracks().invalidate(id,nullptr,true);
    auto it=mounts().find(id);
    if (it!=mounts().end())
        invalidateCannon(id,it->second);
}

void OutpostFlightFeed::observerLost(NetworkId const & target, Client const * client)
{
    tracks().invalidate(target,client,false);
    targetGone(target,client);
}

namespace
{
    struct PriorPose
    {
        CollisionProperty const * property;
        BaseExtent const * shape;
        Transform pose;
    };

    // The collision system overwrites lastTransform before ProjectileManager
    // runs. Capture only active world bodies on frames with a real bolt.
    struct Motion
    {
        std::map<NetworkId,PriorPose> bodies;
        float margin = 0.f;
        bool requested = false;
    };

    Motion & motion()
    {
        static Motion saved;
        return saved;
    }

    void measureMotion()
    {
        Motion & state=motion();
        for (auto const & row : state.bodies)
        {
            auto * const body=NetworkIdManager::getObjectById(row.first);
            auto * const property=body ? body->getCollisionProperty() : nullptr;
            if (!property || !OutpostFlightFeed::previous(*property))
                continue;
            Vector const & offset=property->getBoundingSphere_l().getCenter();
            Vector const from=row.second.pose.rotateTranslate_l2p(offset);
            Vector const to=property->getTransform_o2w().rotateTranslate_l2p(offset);
            float const distance=from.magnitudeBetween(to);
            if (std::isfinite(distance))
                state.margin=std::max(state.margin,distance);
        }
    }
}

void OutpostFlightFeed::captureMotion()
{
    Motion & state=motion();
    state.bodies.clear();
    state.margin=0.f;
    if (!state.requested)
        return;
    state.requested=false;
    if (!ServerWorld::isSpaceScene())
        return;
    auto const * const world=CellProperty::getWorldCellProperty();
    for (auto * body=CollisionProperty::getActiveHead(); body; body=body->getNext())
    {
        auto const & id=body->getOwner().getNetworkId();
        if (id.isValid() && body->getLastCell()==world && body->getCell()==world && body->getExtent_l())
            state.bodies.emplace(id,PriorPose{body,body->getExtent_l(),body->getLastTransform_w()});
    }
}

void OutpostFlightFeed::warped(NetworkId const & id)
{
    motion().bodies.erase(id);
    sourceChanged(id);
}

Transform const * OutpostFlightFeed::previous(CollisionProperty const & property)
{
    auto const & poses=motion().bodies;
    auto it=poses.find(property.getOwner().getNetworkId());
    if (it==poses.end() || it->second.property!=&property || it->second.shape!=property.getExtent_l()
        || property.getCell()!=CellProperty::getWorldCellProperty())
        return nullptr;
    // Linear relative translation is exact for a fixed orientation. The
    // chord between two rotating local frames is not a collision witness.
    // Rotating bodies retain the normal instantaneous native extent test.
    Transform const & was=it->second.pose;
    Transform const & now=property.getTransform_o2w();
    return was.getLocalFrameI_p()==now.getLocalFrameI_p() && was.getLocalFrameJ_p()==now.getLocalFrameJ_p()
        && was.getLocalFrameK_p()==now.getLocalFrameK_p() ? &was : nullptr;
}

float OutpostFlightFeed::sweepMargin()
{
    return motion().margin;
}

void OutpostFlightFeed::update()
{
    measureMotion();
    auto & tracking=tracks();
    if (tracking.pairs.empty() && mounts().empty())
        return;
    unsigned int const now=ServerClock::getInstance().getGameTimeSeconds();
    unsigned int const frame=ServerClock::getInstance().getServerFrame();
    for (auto it=tracking.pairs.begin(); it!=tracking.pairs.end();)
    {
        auto current=it++;
        if (!current->second.read(now,frame,false))
            tracking.close(current->first);
    }
    for (auto it=mounts().begin(); it!=mounts().end();)
    {
        auto current=it++;
        Object * const object=NetworkIdManager::getObjectById(current->first);
        ServerObject * const owner=object ? object->asServerObject() : nullptr;
        ShipObject * const ship=owner ? owner->asShipObject() : nullptr;
        if (!ship || ship->getKill() || !ship->isAuthoritative() || !ship->getObjVars().hasItem(cannonSelector)
            || !ship->getScriptObject() || !ship->getScriptObject()->hasScript(cannonScript))
        {
            retire(current->first,current->second);
            mounts().erase(current);
        }
        else if (ServerWorld::isSpaceScene() && ship->isInWorld() && ship->getCurrentChassisHitPoints()>0.f)
            aim(*ship,current->second);
        else
            retire(current->first,current->second);
    }
}

int OutpostFlightFeed::fired(ShipObject & ship, int station, Vector const & position,
    Vector const & direction, float latency, float length, float speed, float life)
{
    auto const found=mounts().find(ship.getNetworkId());
    JavaLibrary * const java=JavaLibrary::instance();
    if (found==mounts().end() || found->second.station!=station || !java
        || !ServerWorld::isSpaceScene() || !available(ship,cannonScript,cannonSelector))
        return 0;
    static int lastSerial=0;
    if (lastSerial==std::numeric_limits<int>::max())
        return 0;
    int const serial=++lastSerial;
    std::vector<float> launch={position.x,position.y,position.z,direction.x,direction.y,direction.z,
        latency,length,speed,life};
    ScriptParams args;
    args.addParam(serial);
    args.addParam(station);
    args.addParam(launch);
    args.addParam(0);
    int const result=java->runScript(ship.getNetworkId(),cannonScript,"outpostCannonFired","iif[i*",args);
    if (result!=SCRIPT_CONTINUE || args.getIntParam(3)!=431)
        return 0;
    motion().requested=true;
    return serial;
}

int OutpostFlightFeed::sweep(ShipObject & ship, int & serial, std::vector<NetworkId> const & bodies,
    std::vector<float> const & step)
{
    JavaLibrary * const java=JavaLibrary::instance();
    if (serial>0 && java && available(ship,cannonScript,cannonSelector) && bodies.size()<=4096)
    {
        ScriptParams args;
        args.addParam(serial);
        args.addParam(bodies);
        args.addParam(step);
        args.addParam(-2);
        int const result=java->runScript(ship.getNetworkId(),cannonScript,"outpostCannonSweep","iO[f[i*",args);
        int const pick=args.getIntParam(3);
        if (result==SCRIPT_CONTINUE && pick>=-1 && pick<static_cast<int>(bodies.size()))
        {
            if (pick<0)
                motion().requested=true;
            return pick;
        }
    }
    serial=0;
    return -1;
}
