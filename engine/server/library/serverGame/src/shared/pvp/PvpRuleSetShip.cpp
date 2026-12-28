// ======================================================================
//
// PvpRuleSetShip.cpp
//
// Copyright 2004 Sony Online Entertainment
//
// ======================================================================

#include "serverGame/FirstServerGame.h"
#include "serverGame/PvpRuleSetShip.h"

#include "serverGame/AiShipAttackTargetList.h"
#include "serverGame/ConfigServerGame.h"
#include "serverGame/CreatureObject.h"
#include "serverGame/PvpFactions.h"
#include "serverGame/PvpInternal.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipAiReactionManager.h"
#include "serverGame/ShipController.h"
#include "serverGame/ShipObject.h"
#include "serverUtility/PvpEnemy.h"
#include "sharedFoundation/DynamicVariableList.h"
#include "sharedObject/NetworkIdManager.h"
#include <map>

// ======================================================================

namespace
{
	CreatureObject *getBountyOwner(ShipObject const &ship)
	{
		// A POB pilot or gunner need not be the owner. Follow the owner's containment
		// chain through chairs and interior cells, including an empty pilot station.
		ServerObject * const object = safe_cast<ServerObject *>(NetworkIdManager::getObjectById(ship.getOwnerId()));
		CreatureObject * const owner = object ? object->asCreatureObject() : nullptr;
		return owner && ShipObject::getContainingShipObject(owner) == &ship ? owner : nullptr;
	}

	bool isAtmosphericPvpPair(ShipObject const &actor, ShipObject const &target)
	{
		return ConfigServerGame::getAtmosphericFlightPvpEnabled() &&
			actor.isAtmosphericPlayerShip() && target.isAtmosphericPlayerShip();
	}

	bool hasContract(CreatureObject const *a, CreatureObject const *b)
	{
		return a && b && a != b &&
			((a->hasBounty(*b) && a->hasBountyMissionForTarget(b->getNetworkId())) ||
			 (b->hasBounty(*a) && b->hasBountyMissionForTarget(a->getNetworkId())));
	}

	bool isBountyFight(ShipObject const &actor, ShipObject const &target)
	{
		if (!actor.isPlayerShip() || !target.isPlayerShip() ||
			(!ServerWorld::isSpaceScene() && !isAtmosphericPvpPair(actor, target)))
			return false;

		// The Sorosuub Luxury Yacht has script invincibility independent of load immunity.
		if (actor.getObjVars().hasItem("intInvincible") || target.getObjVars().hasItem("intInvincible"))
			return false;

		return hasContract(getBountyOwner(actor), getBountyOwner(target));
	}
}

// A validated launcher impact or manual gun hit can engage the two bounty
// principals without making a ship attackable by ordinary ground weapons.
bool PvpRuleSetShip::isMixedBountyAttack(TangibleObject const &actor, TangibleObject const &target)
{
	if (ServerWorld::isSpaceScene() || ConfigServerGame::getPvpDisableCombat() ||
		!ConfigServerGame::getAtmosphericFlightPvpEnabled())
		return false;

	ShipObject const * const ship = actor.asShipObject() ? actor.asShipObject() : target.asShipObject();
	CreatureObject const * const ground = actor.asShipObject() ? target.asCreatureObject() : actor.asCreatureObject();
	return ship && ship->isAtmosphericPlayerShip() && ground && ground->isPlayerControlled() &&
		!ShipObject::getContainingShipObject(ground) &&
		!ship->getObjVars().hasItem("intInvincible") && hasContract(getBountyOwner(*ship), ground);
}

void PvpRuleSetShip::getAttackRepercussions(TangibleObject const &actor, TangibleObject const &target, std::vector<PvpEnemy> &actorRepercussions, std::vector<PvpEnemy> &targetRepercussions) const
{
	actorRepercussions.clear();
	targetRepercussions.clear();
	ShipObject const * const a = actor.asShipObject();
	ShipObject const * const b = target.asShipObject();
	if ((a && b) ? isBountyFight(*a, *b) : isMixedBountyAttack(actor, target))
	{
		actorRepercussions.push_back(PvpEnemy(b ? b->getOwnerId() : target.getNetworkId(), PvpFactions::getBountyDuelFactionId(), -1));
		targetRepercussions.push_back(PvpEnemy(a ? a->getOwnerId() : actor.getNetworkId(), PvpFactions::getBountyDuelFactionId(), -1));
	}
}

void PvpRuleSetShip::applyRepercussions(TangibleObject &actor, TangibleObject &target, std::vector<PvpEnemy> const &actorRepercussions, std::vector<PvpEnemy> const &targetRepercussions)
{
	// Only actual attacks set the engagement flags. They belong to the two characters.
	if (!actorRepercussions.empty() && actorRepercussions.front().enemyFaction == PvpFactions::getBountyDuelFactionId())
	{
		CreatureObject * const a = actor.asShipObject() ? getBountyOwner(*actor.asShipObject()) : actor.asCreatureObject();
		CreatureObject * const b = target.asShipObject() ? getBountyOwner(*target.asShipObject()) : target.asCreatureObject();
		if (a && b)
			PvpRuleSetBase::applyRepercussions(*a, *b, actorRepercussions, targetRepercussions);
		return;
	}
	PvpRuleSetBase::applyRepercussions(actor, target, actorRepercussions, targetRepercussions);
}

bool PvpRuleSetShip::canAttack(TangibleObject const &actor, TangibleObject const &target) const
{
	// no attacking invulnerable targets
	if (target.isInvulnerable())
		return false;

	// Cannot attack yourself
	if (&actor == &target)
		return false;

	ShipObject const * const actorShip = actor.asShipObject();
	ShipObject const * const targetShip = target.asShipObject();

	// Ships may only attack other ships
	if (!actorShip || !targetShip)
		return false;

	if (actorShip->isPlayerShip() && targetShip->isPlayerShip())
	{
		// Either side may initiate a space bounty. Enemy status uses this same check.
		if (isBountyFight(*actorShip, *targetShip))
			return true;

		// dueling player ships can attack each other
		if (   PvpInternal::hasDuelEnemyFlag(*actorShip, targetShip->getNetworkId())
		    && PvpInternal::hasDuelEnemyFlag(*targetShip, actorShip->getNetworkId()))
			return true;
		// battlefield zones and pvp with both declared fall through to npc rules, otherwise cannot attack
		if (!ServerWorld::isSpaceBattlefieldZoneWithPvp() && (!PvpInternal::isDeclared(*actorShip) || !PvpInternal::isDeclared(*targetShip)))
			return false;
	}

	// if the ships are of the same space faction, they cannot attack each other
	uint32 const actorFaction = actorShip->getSpaceFaction();
	if (actorFaction && actorFaction == targetShip->getSpaceFaction())
		return false;

	// if either is an ally of the other, they cannot attack each other
	return    !ShipAiReactionManager::isAlly(*actorShip, *targetShip)
	       && !ShipAiReactionManager::isAlly(*targetShip, *actorShip);
}

// ----------------------------------------------------------------------

bool PvpRuleSetShip::isEnemy(TangibleObject const &actor, TangibleObject const &target) const
{
	// You are not your own enemy, usually
	if (&actor == &target)
		return false;

	ShipObject const * const actorShip = actor.asShipObject();
	ShipObject const * const targetShip = target.asShipObject();

	// Ships may only attack other ships
	if (!actorShip || !targetShip)
		return false;

	if (actorShip->isPlayerShip() && targetShip->isPlayerShip())
	{
		// consider players enemies if they can attack each other
		return canAttack(actor, target);
	}

	// at least 1 npc is involved, or this is a space battlefield zone, so see if they are enemies
	if (ShipAiReactionManager::isEnemy(*actorShip, *targetShip))
	{
		return true;
	}

	if ((!actorShip->isPlayerShip()) && (targetShip->isPlayerShip()))
	{
		ShipController const * const actorController = safe_cast<ShipController const *>(actorShip->getController());

		if (actorController != 0)
		{
			CachedNetworkId const targetCachedNetworkId(*targetShip);
			AiShipAttackTargetList const & actorAttackList = actorController->getAttackTargetList();
			AiShipAttackTargetList::TargetList::const_iterator ii = actorAttackList.getUnSortedTargetList().find(targetCachedNetworkId);

			if (ii != actorAttackList.getUnSortedTargetList().end())
			{
				return true;
			}
		}
	}
	return false;
}

// ----------------------------------------------------------------------

bool PvpRuleSetShip::isDuelingAllowed(TangibleObject const &actor, TangibleObject const &target) const
{
	ShipObject const *const actorShip = actor.asShipObject();
	ShipObject const *const targetShip = target.asShipObject();

	if (actorShip && targetShip && actorShip->isPlayerShip() && targetShip->isPlayerShip())
	{
		CreatureObject const * actorPilot = actorShip->getPilot();
		CreatureObject const * targetPilot = targetShip->getPilot();
		
		// Don't know whether it is valid to PvP a pilot-less ship, but previous behavior 
		//  allowed it so I will maintain it.
		return (!actorPilot || !actorPilot->isInTutorial()) && (!targetPilot || !targetPilot->isInTutorial());
	}

	return false;
}

// ======================================================================

