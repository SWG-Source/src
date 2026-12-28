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
#include "serverGame/GuildInterface.h"
#include "serverGame/PvpFactions.h"
#include "serverGame/PvpInternal.h"
#include "serverGame/ServerWorld.h"
#include "serverGame/ShipAiReactionManager.h"
#include "serverGame/ShipController.h"
#include "serverGame/ShipObject.h"
#include "serverUtility/PvpEnemy.h"
#include "sharedFoundation/DynamicVariableList.h"
#include "sharedObject/NetworkIdManager.h"
#include <ctime>
#include <map>

// ======================================================================

namespace
{
	CreatureObject *getOwnerAboard(ShipObject const &ship)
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

	CreatureObject const *getGuildParticipant(ShipObject const &ship)
	{
		// An interior ship follows its owner anywhere aboard, even with an empty chair.
		CreatureObject const * const player = ship.getPortalProperty() ? getOwnerAboard(ship) : ship.getPilot();
		return player && player->isPlayerControlled() ? player : nullptr;
	}

	bool hasSpaceGuildState(CreatureObject const &player, char const *readyAt, int now)
	{
		// SWG-291 publishes id last. Missing or stale membership grants nothing.
		int guild = 0, ready = 0;
		return player.getObjVars().getItem("guild.space.id", guild) && guild > 0 && guild == player.getGuildId() &&
			player.getObjVars().getItem(readyAt, ready) && ready <= now;
	}

	bool canFightGuildWar(CreatureObject const &player, int now)
	{
		int enabled = 0;
		return hasSpaceGuildState(player, "guild.space.warReadyAt", now) &&
			player.getObjVars().getItem("guild.space.warEnabled", enabled) && enabled == 1;
	}

	bool isSpaceGuildWarOpponent(CreatureObject const &a, CreatureObject const &b, int now)
	{
		return a.getGuildId() != b.getGuildId() && canFightGuildWar(a, now) && canFightGuildWar(b, now) &&
			GuildInterface::hasDeclaredWarAgainst(a.getGuildId(), b.getGuildId()) &&
			GuildInterface::hasDeclaredWarAgainst(b.getGuildId(), a.getGuildId());
	}

	bool isSpaceSquadOpponent(CreatureObject const &a, CreatureObject const &b, int now)
	{
		int first = 0, second = 0, firstPairs = 0, secondPairs = 0;
		if (!hasSpaceGuildState(a, "guild.space.squadReadyAt", now) ||
			!hasSpaceGuildState(b, "guild.space.squadReadyAt", now) ||
			!a.getObjVars().getItem("guild.space.squads", first) || !b.getObjVars().getItem("guild.space.squads", second) ||
			!a.getObjVars().getItem("guild.space.pairs", firstPairs) || !b.getObjVars().getItem("guild.space.pairs", secondPairs))
			return false;

		// Match atmospheric_flight.getGuildSquadMatchups. Both snapshots must enable the pair.
		int const enabled = firstPairs & secondPairs;
		int pair = 1; // AB, AC, AD, BC, BD, CD
		for (int left = 1; left < 8; left <<= 1)
			for (int right = left << 1; right <= 8; right <<= 1, pair <<= 1)
				if ((enabled & pair) && (((first & left) && (second & right)) || ((first & right) && (second & left))))
					return true;
		return false;
	}

	bool isGuildFight(ShipObject const &actor, ShipObject const &target)
	{
		if ((!ServerWorld::isSpaceScene() && !isAtmosphericPvpPair(actor, target)) ||
			actor.getObjVars().hasItem("intInvincible") || target.getObjVars().hasItem("intInvincible"))
			return false;

		CreatureObject const * const a = getGuildParticipant(actor);
		CreatureObject const * const b = getGuildParticipant(target);
		if (!a || !b || a == b || !a->getGuildId() || !b->getGuildId())
			return false;

		int const now = static_cast<int>(::time(nullptr));
		return a->getGuildId() == b->getGuildId() ? isSpaceSquadOpponent(*a, *b, now) : isSpaceGuildWarOpponent(*a, *b, now);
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

		return hasContract(getOwnerAboard(actor), getOwnerAboard(target));
	}
}

// The mixed kill callback runs before ship recovery. Only the actual participant
// may earn or concede a guild war kill, irrespective of ground war permissions.
bool PvpRuleSetShip::isMixedGuildWarKill(ShipObject const &ship, CreatureObject const &aboard, CreatureObject const &ground, int now)
{
	return ConfigServerGame::getAtmosphericFlightPvpEnabled() && !ConfigServerGame::getPvpDisableCombat() &&
		ship.isAtmosphericPlayerShip() && getGuildParticipant(ship) == &aboard && ground.isPlayerControlled() &&
		!ShipObject::getContainingShipObject(&ground) && isSpaceGuildWarOpponent(aboard, ground, now);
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
		!ship->getObjVars().hasItem("intInvincible") && hasContract(getOwnerAboard(*ship), ground);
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
		CreatureObject * const a = actor.asShipObject() ? getOwnerAboard(*actor.asShipObject()) : actor.asCreatureObject();
		CreatureObject * const b = target.asShipObject() ? getOwnerAboard(*target.asShipObject()) : target.asCreatureObject();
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

		if (isGuildFight(*actorShip, *targetShip))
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

