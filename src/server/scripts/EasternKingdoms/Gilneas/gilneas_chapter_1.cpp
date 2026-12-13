/*
* This file is part of the TrinityCore Project. See AUTHORS file for Copyright information
*
* This program is free software; you can redistribute it and/or modify it
* under the terms of the GNU General Public License as published by the
* Free Software Foundation; either version 2 of the License, or (at your
* option) any later version.
*
* This program is distributed in the hope that it will be useful, but WITHOUT
* ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
* FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
* more details.
*
* You should have received a copy of the GNU General Public License along
* with this program. If not, see <http://www.gnu.org/licenses/>.
*/

#include "ScriptMgr.h"
#include "CreatureAIImpl.h"
#include "Log.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "PathGenerator.h"
#include "Player.h"
#include "PhasingHandler.h"
#include "ScriptedCreature.h"
#include "SpellInfo.h"
#include "SpellScript.h"
#include "TemporarySummon.h"

namespace Scripts::EasternKingdoms::Gilneas::Chapter1
{
    namespace Creatures
    {
        static constexpr uint32 EvacuationStalkerFirst = 35830;
        static constexpr uint32 EvacuationStalkerNear = 35010;
        static constexpr uint32 EvacuationStalkerFar = 35011;
        static constexpr uint32 RampagingWorgen = 34884;
    }

    namespace Events
    {
        namespace EvacuateTheMerchantSquare
        {
            static constexpr uint32 TalkFrightened = 1;
            static constexpr uint32 MoveToNearStalker = 2;
            static constexpr uint32 MoveToFarStalker = 3;
            static constexpr uint32 FrightenedDespawn = 4;
        }

        namespace GilneasCityGuard
        {
            static constexpr uint32 SeekRampagingWorgen = 1;
        }
    }

    namespace Texts
    {
        namespace FrightenedCitizen
        {
            static constexpr uint32 SayFrightenedCitizenRescue = 0;
        }
    }

    namespace Points
    {
        static constexpr uint32 PointStalkerFirst = 1;
        static constexpr uint32 PointStalkerNear = 2;
        static constexpr uint32 PointStalkerFar = 3;
    }

// 34981 - Frightened Citizen
// 35836 - Frightened Citizen
struct npc_frightened_citizen : public ScriptedAI
{
    npc_frightened_citizen(Creature* creature) : ScriptedAI(creature) {}

    void IsSummonedBy(WorldObject* /*summoner*/) override
    {
        me->SetReactState(REACT_PASSIVE);

        if (Creature* stalkerNear = me->FindNearestCreature(Creatures::EvacuationStalkerFirst, 20.0f))
            me->GetMotionMaster()->MovePoint(Points::PointStalkerFirst, stalkerNear->GetPosition(), true);
    }

    void MovementInform(uint32 type, uint32 id) override
    {
        if (type != POINT_MOTION_TYPE)
            return;

        switch (id)
        {
            case Points::PointStalkerFirst:
                _events.ScheduleEvent(Events::EvacuateTheMerchantSquare::TalkFrightened, 1s);
                break;
            case Points::PointStalkerNear:
                _events.ScheduleEvent(Events::EvacuateTheMerchantSquare::MoveToFarStalker, 1ms);
                break;
            case Points::PointStalkerFar:
                _events.ScheduleEvent(Events::EvacuateTheMerchantSquare::FrightenedDespawn, 1ms);
                break;
            default:
                break;
        }
    }

    void UpdateAI(uint32 diff) override
    {
        _events.Update(diff);

        while (uint32 eventId = _events.ExecuteEvent())
        {
            switch (eventId)
            {
                case Events::EvacuateTheMerchantSquare::TalkFrightened:
                    if (TempSummon* summon = me->ToTempSummon())
                    {
                        if (Unit* summoner = summon->GetSummonerUnit())
                        {
                            if (Player* player = summoner->ToPlayer())
                            {
                                player->KilledMonsterCredit(Creatures::EvacuationStalkerFirst);
                                Talk(Texts::FrightenedCitizen::SayFrightenedCitizenRescue, summoner);
                            }
                        }
                    }
                    _events.ScheduleEvent(Events::EvacuateTheMerchantSquare::MoveToNearStalker, 2s);
                    break;
                case Events::EvacuateTheMerchantSquare::MoveToNearStalker:
                    if (Creature* stalker = me->FindNearestCreature(Creatures::EvacuationStalkerFar, 50.0f))
                        me->GetMotionMaster()->MovePoint(Points::PointStalkerFar, stalker->GetPosition(), true);
                    else if (Creature* stalker = me->FindNearestCreature(Creatures::EvacuationStalkerNear, 100.0f))
                        me->GetMotionMaster()->MovePoint(Points::PointStalkerNear, stalker->GetPosition(), true);
                    break;
                case Events::EvacuateTheMerchantSquare::MoveToFarStalker:
                    if (Creature* stalker = me->FindNearestCreature(Creatures::EvacuationStalkerFar, 500.0f))
                        me->GetMotionMaster()->MovePoint(Points::PointStalkerFar, stalker->GetPosition(), true);
                    break;
                case Events::EvacuateTheMerchantSquare::FrightenedDespawn:
                    me->DespawnOrUnsummon();
                    break;
                default:
                    break;
            }
        }
    }
private:
    EventMap _events;
};

// 34916 - Gilneas City Guard
// Actively engages nearby Rampaging Worgen (34884).
//
// Official faction data (client DB2 FactionTemplate 12.1.5) makes the guard
// FRIENDLY to the worgen (2173.Friend_0 = 24, the worgen's faction), so the
// guard never attacks it on its own, while the worgen (2174.Enemies_0 = 1134)
// treats the guard as hostile. This AI forces the guard to engage.
//
// Notes on the implementation:
//   - The search uses a grid creature list plus a manual 2D distance check.
//     WorldObject::FindNearestCreature uses a 3D range check, which misses
//     targets that are on a different height level (e.g. standing on a roof).
//   - The check is not gated on UpdateVictim(): doing so prevented the search
//     from ever running for a creature that had no victim yet.
//   - No home-position restriction: the guard is allowed to chase.
struct npc_gilneas_city_guard : public ScriptedAI
{
    npc_gilneas_city_guard(Creature* creature) : ScriptedAI(creature) { }

    void Reset() override
    {
        _events.Reset();
        _events.ScheduleEvent(Events::GilneasCityGuard::SeekRampagingWorgen, 1s, 2s);
    }

    void UpdateAI(uint32 diff) override
    {
        _events.Update(diff);

        while (uint32 eventId = _events.ExecuteEvent())
        {
            switch (eventId)
            {
                case Events::GilneasCityGuard::SeekRampagingWorgen:
                    SeekRampagingWorgen();
                    _events.ScheduleEvent(Events::GilneasCityGuard::SeekRampagingWorgen, 1s, 2s);
                    break;
                default:
                    break;
            }
        }

        // TEMPORARY DIAGNOSTIC
        _diagTimer += diff;
        if (_diagTimer >= DiagInterval)
        {
            _diagTimer = 0;
            Diag();
        }

        if (!UpdateVictim())
        {
            ReturnToPost();
            return;
        }

        me->DoMeleeAttackIfReady();
    }

private:
    void SeekRampagingWorgen()
    {
        if (!me->IsAlive() || me->IsInEvadeMode())
            return;

        Unit* victim = me->GetVictim();

        // Already fighting a worgen: a victim alone does not move the creature,
        // only a chase generator does, so keep that one armed.
        if (victim && victim->GetEntry() == Creatures::RampagingWorgen && victim->IsAlive())
        {
            EnsureChase(victim);
            return;
        }

        // Busy with a player: do not abandon that fight for a worgen.
        if (victim && victim->IsPlayer())
            return;

        // Anything else (no victim at all, or combat with a non-worgen creature)
        // still has to search.  The old code returned here and that silently
        // disabled the whole search for any guard that happened to be in combat.

        // Collect every living worgen in horizontal range, nearest first.
        std::vector<Creature*> worgen;
        me->GetCreatureListWithEntryInGrid(worgen, Creatures::RampagingWorgen, 50.0f);

        std::vector<std::pair<float, Creature*>> candidates;
        candidates.reserve(worgen.size());

        for (Creature* worgenCreature : worgen)
        {
            // Engage any living worgen in range, even one that is already fighting
            // citizens or players: that is exactly the case a city guard must react
            // to.  Skipping in-combat worgen made the guard ignore everything.
            if (!worgenCreature->IsAlive())
                continue;

            // 2D (horizontal) distance: a worgen on a roof must still be found.
            float distance = me->GetDistance2d(worgenCreature);
            if (distance > SearchRadius)
                continue;

            candidates.emplace_back(distance, worgenCreature);
        }

        std::sort(candidates.begin(), candidates.end(),
            [](std::pair<float, Creature*> const& left, std::pair<float, Creature*> const& right)
            {
                return left.first < right.first;
            });

        for (std::pair<float, Creature*> const& candidate : candidates)
        {
            Creature* worgenCreature = candidate.second;

            // Already inside melee reach: no path needed, just fight.
            if (candidate.first <= me->GetMeleeRange(worgenCreature))
            {
                AttackStart(worgenCreature);
                return;
            }

            // Skip targets the navmesh cannot reach: a worgen behind a wall, inside a
            // house or on a rooftop.  ChaseMovementGenerator gives up the moment
            // CalculatePath() reports PATHFIND_NOPATH (StopMoving + CanNotReachTarget),
            // so locking onto such a worgen leaves the guard staring at it forever
            // instead of walking to another one that it can actually reach.
            PathGenerator path(me);
            path.CalculatePath(worgenCreature->GetPositionX(), worgenCreature->GetPositionY(), worgenCreature->GetPositionZ(), false);
            if (path.GetPathType() & PATHFIND_NOPATH)
                continue;

            AttackStart(worgenCreature);
            return;
        }
    }

    // Re-arm the chase if the creature still has a worgen victim but is no longer
    // moving towards it.  StartDefaultCombatMovement() is what actually installs the
    // CHASE_MOTION_TYPE generator; Unit::Attack() alone only sets the victim.
    void EnsureChase(Unit* victim)
    {
        if (me->IsInEvadeMode() || me->IsMovementPreventedByCasting())
            return;

        if (me->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
            return;

        TC_LOG_INFO("scripts.gilneas", "GUARD {} re-arming chase on worgen {}",
            me->GetGUID().ToString(), victim->GetGUID().ToString());

        me->StartDefaultCombatMovement(victim);
    }

    // TEMPORARY DIAGNOSTIC: one line per guard whenever a worgen is close by, so we
    // can see which link of the chain is broken: no victim, victim without chase,
    // chase that cannot reach, or a guard stuck in evade.
    void Diag()
    {
        if (!me->IsAlive())
            return;

        std::vector<Creature*> worgen;
        me->GetCreatureListWithEntryInGrid(worgen, Creatures::RampagingWorgen, 50.0f);

        Creature* nearest = nullptr;
        float nearestDistance = 0.0f;
        for (Creature* worgenCreature : worgen)
        {
            float distance = me->GetDistance2d(worgenCreature);
            if (!nearest || distance < nearestDistance)
            {
                nearest = worgenCreature;
                nearestDistance = distance;
            }
        }

        if (!nearest || nearestDistance > DiagRadius)
            return;

        Unit* victim = me->GetVictim();

        // Only log transitions: 30 guards sampling every 2 seconds flooded Server.log
        // with ~15 lines per second and buried everything else.
        DiagState nowState;
        nowState.inCombat = me->IsInCombat();
        nowState.victimEntry = victim ? victim->GetEntry() : 0;
        nowState.evade = me->IsInEvadeMode();
        nowState.cannotReach = me->CanNotReachTarget();
        nowState.motion = uint8(me->GetMotionMaster()->GetCurrentMovementGeneratorType());
        nowState.distance = int32(nearestDistance);
        if (nowState == _lastDiagState)
            return;

        _lastDiagState = nowState;

        TC_LOG_INFO("scripts.gilneas", "GUARD DIAG {} inCombat {} victim {} engaged {} evade {} motion {} cannotReach {} notMove {} homeDist {:.1f} | worgen dist {:.1f} alive {} inCombat {} evade {} cannotReach {} motion {} victim {} | canSee {} canAttack {} accessible {}",
            me->GetGUID().ToString(),
            me->IsInCombat(),
            victim ? victim->GetEntry() : 0,
            me->IsEngaged(),
            me->IsInEvadeMode(),
            uint32(me->GetMotionMaster()->GetCurrentMovementGeneratorType()),
            me->CanNotReachTarget(),
            me->HasUnitState(UNIT_STATE_NOT_MOVE),
            me->GetDistance(me->GetHomePosition()),
            nearestDistance,
            nearest->IsAlive(),
            nearest->IsInCombat(),
            nearest->IsInEvadeMode(),
            nearest->CanNotReachTarget(),
            uint32(nearest->GetMotionMaster()->GetCurrentMovementGeneratorType()),
            nearest->GetVictim() ? nearest->GetVictim()->GetEntry() : 0,
            me->CanSeeOrDetect(nearest),
            me->CanCreatureAttack(nearest),
            nearest->isInAccessiblePlaceFor(me));
    }

    // Walk back to the spawn point once combat is over, otherwise the guards pile
    // up around the last corpse instead of holding their posts.  EnterEvadeMode()
    // already does CombatStop() + MoveTargetedHome() + Reset(), and _EnterEvadeMode
    // bails out while UNIT_STATE_EVADE is set, so calling it every tick while the
    // guard is walking home is a cheap no-op.
    void ReturnToPost()
    {
        if (me->IsInCombat())
        {
            EnterEvadeMode();
            return;
        }

        if (me->GetDistance(me->GetHomePosition()) > ReturnHomeDistance)
            EnterEvadeMode();
    }

    // Detection radius (horizontal).  The guard walks over to any worgen inside
    // this radius on its own - nothing has to be pulled to it.
    static constexpr float SearchRadius = 20.0f;

    // Distance from the home position that still counts as "at the post".
    static constexpr float ReturnHomeDistance = 5.0f;

    // TEMPORARY DIAGNOSTIC knobs.
    static constexpr uint32 DiagInterval = 2000;
    static constexpr float DiagRadius = 30.0f;

    // Everything Diag() logs, reduced to the fields that matter for a transition.
    struct DiagState
    {
        bool inCombat = false;
        uint32 victimEntry = 0;
        bool evade = false;
        bool cannotReach = false;
        uint8 motion = 0;
        int32 distance = -1;

        bool operator==(DiagState const& other) const
        {
            return inCombat == other.inCombat && victimEntry == other.victimEntry && evade == other.evade
                && cannotReach == other.cannotReach && motion == other.motion && distance == other.distance;
        }
    };

    EventMap _events;
    uint32 _diagTimer = 0;
    DiagState _lastDiagState;
};

// 67869 - Knocking
class spell_gilneas_knocking : public SpellScript
{
    bool Validate(SpellInfo const* spellInfo) override
    {
        return ValidateSpellInfo(
        {
            uint32(spellInfo->GetEffect(EFFECT_1).CalcValueAsInt()),
            uint32(spellInfo->GetEffect(EFFECT_2).CalcValueAsInt())
        });
    }

    void HandleEffect()
    {
        GetCaster()->CastSpell(GetCaster(), GetEffectInfo(RAND(EFFECT_1, EFFECT_2)).CalcValueAsInt(), true);
    }

    void Register() override
    {
        OnCast += SpellCastFn(spell_gilneas_knocking::HandleEffect);
    }
};
}

void AddSC_gilneas_chapter_1()
{
    using namespace Scripts::EasternKingdoms::Gilneas::Chapter1;

    // Creatures
    RegisterCreatureAI(npc_frightened_citizen);
    RegisterCreatureAI(npc_gilneas_city_guard);

    // Spells
    RegisterSpellScript(spell_gilneas_knocking);
}
