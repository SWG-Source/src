// ======================================================================
//
// PvpRuleSetShip.h
//
// Copyright 2004 Sony Online Entertainment
//
// ======================================================================

#ifndef _PvpRuleSetShip_H
#define _PvpRuleSetShip_H

// ======================================================================

#include "serverGame/PvpRuleSetBase.h"

// ======================================================================

class CreatureObject;
class ShipObject;

class PvpRuleSetShip: public PvpRuleSetBase
{
public:
	static bool isMixedGuildWarKill(ShipObject const &ship, CreatureObject const &aboard, CreatureObject const &ground, int now);
	static bool isMixedBountyAttack(TangibleObject const &actor, TangibleObject const &target);

	virtual void getAttackRepercussions(TangibleObject const &actor, TangibleObject const &target, std::vector<PvpEnemy> &actorRepercussions, std::vector<PvpEnemy> &targetRepercussions) const;
	virtual void applyRepercussions(TangibleObject &actor, TangibleObject &target, std::vector<PvpEnemy> const &actorRepercussions, std::vector<PvpEnemy> const &targetRepercussions);
	virtual bool canAttack(TangibleObject const &actor, TangibleObject const &target) const;
	virtual bool isEnemy(TangibleObject const &actor, TangibleObject const &target) const;
	virtual bool isDuelingAllowed(TangibleObject const &actor, TangibleObject const &target) const;
};

// ======================================================================

#endif // _PvpRuleSetShip_H

