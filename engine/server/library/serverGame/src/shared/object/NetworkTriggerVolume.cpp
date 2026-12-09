// NetworkTriggerVolume.cpp
// Copyright 2000-01, Sony Online Entertainment Inc., all rights reserved. 

//-----------------------------------------------------------------------

#include "serverGame/FirstServerGame.h"
#include "NetworkTriggerVolume.h"

#include "serverGame/Client.h"
#include "serverGame/ConfigServerGame.h"
#include "serverGame/CreatureObject.h"
#include "serverGame/ObserveTracker.h"
#include "serverGame/ServerObject.h"
#include "serverGame/ShipObject.h"

//-----------------------------------------------------------------------

namespace NetworkTriggerVolumeNamespace
{
	void getObservingClients(ServerObject &object, std::set<Client *> &clients)
	{
		Client * const controllingClient = object.getClient();
		if (controllingClient)
			clients.insert(controllingClient);

		ShipObject * const ship = object.asShipObject();
		if (!ship || !ship->isPlayerShip())
			return;

		std::vector<CreatureObject *> passengers;
		ship->findAllPassengers(passengers, true);
		for (std::vector<CreatureObject *>::const_iterator i = passengers.begin(); i != passengers.end(); ++i)
		{
			Client * const passengerClient = (*i)->getClient();
			if (passengerClient)
				clients.insert(passengerClient);
		}
	}
}

//-----------------------------------------------------------------------

NetworkTriggerVolume::NetworkTriggerVolume(ServerObject & owner, real radius) :
	TriggerVolume(owner, radius, NetworkTriggerVolumeNamespace::NetworkTriggerVolumeName, true)
{
}

//-----------------------------------------------------------------------

NetworkTriggerVolume::~NetworkTriggerVolume()
{
}

//-----------------------------------------------------------------------

bool NetworkTriggerVolume::isNetworkTriggerVolume() const
{
	return true;
}
	
//-----------------------------------------------------------------------

void NetworkTriggerVolume::virtualOnEnter(ServerObject& object)
{
	// we never observe ourself due to trigger volumes
	if (&object == &getOwner())
		return;

	std::set<Client *> clients;
	NetworkTriggerVolumeNamespace::getObservingClients(object, clients);
	for (std::set<Client *>::const_iterator i = clients.begin(); i != clients.end(); ++i)
	{
		DEBUG_REPORT_LOG(ConfigServerGame::getLogObservers() && object.asShipObject(),
			("atmospheric ground observation enter: ship=%s client=%s observedObject=%s radius=%g\n",
			object.getNetworkId().getValueString().c_str(),
			(*i)->getCharacterObjectId().getValueString().c_str(),
			getOwner().getNetworkId().getValueString().c_str(),
			getRadius()));
		ObserveTracker::onClientEnteredNetworkTriggerVolume(**i, *this);
	}
}

//-----------------------------------------------------------------------

void NetworkTriggerVolume::virtualOnExit(ServerObject& object)
{
	std::set<Client *> clients;
	NetworkTriggerVolumeNamespace::getObservingClients(object, clients);
	for (std::set<Client *>::const_iterator i = clients.begin(); i != clients.end(); ++i)
	{
		DEBUG_REPORT_LOG(ConfigServerGame::getLogObservers() && object.asShipObject(),
			("atmospheric ground observation exit: ship=%s client=%s observedObject=%s radius=%g\n",
			object.getNetworkId().getValueString().c_str(),
			(*i)->getCharacterObjectId().getValueString().c_str(),
			getOwner().getNetworkId().getValueString().c_str(),
			getRadius()));
		ObserveTracker::onClientExitedNetworkTriggerVolume(**i, *this);
	}
}

//-----------------------------------------------------------------------
