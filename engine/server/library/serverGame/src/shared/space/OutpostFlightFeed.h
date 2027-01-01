#ifndef INCLUDED_OutpostFlightFeed_H
#define INCLUDED_OutpostFlightFeed_H

#include <cstdint>
#include <vector>

class Client;
class CollisionProperty;
class Transform;
class NetworkId;
class ShipObject;
class Vector;

// Ship simulation and script callbacks run on the same game thread. Do not
// carry object pointers, a pilot's authority or contact history across zones.
namespace OutpostFlightFeed
{
    void sourceChanged(NetworkId const & ship);
    void focusChanged(NetworkId const & ship);
    void observerLost(NetworkId const & target, Client const * client);
    void captureMotion();
    void warped(NetworkId const & body);
    Transform const * previous(CollisionProperty const & body);
    float sweepMargin();
    void update();

    // 1 opens on the sender, 2 samples on the recipient, 0 retires the
    // original subscription. Field order matches the Java wingman reader.
    bool contact(NetworkId const & recipient, NetworkId const & leader,
        NetworkId const & target, std::int64_t ticket, int mode, int seconds,
        int range, std::int64_t (&reading)[11]);
    bool mountCannon(NetworkId const & ship, int weapon);
    int sweep(ShipObject & ship, int & serial, std::vector<NetworkId> const & bodies, std::vector<float> const & step);
    int fired(ShipObject & ship, int station, Vector const & position,
        Vector const & direction, float latency, float length, float speed, float life);
}

#endif
