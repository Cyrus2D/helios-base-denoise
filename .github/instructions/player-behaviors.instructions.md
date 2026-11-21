---
applyTo: "src/player/**"
---
# HELIOS Player Behaviors (src/player)

## TL;DR
`sample_player` is one `rcsc::PlayerAgent` subclass whose every cycle runs a fixed priority chain (preprocess, shoot/force-kick/pass-receive checks, planner graph, then role or set-play), and whose roles and behaviors are plain classes selected through `Strategy`.
- Entry: `main_player.cpp` → `SamplePlayer::actionImpl()` (`sample_player.cpp:219`).
- Roles resolve only through the 11 names registered in the `Strategy` constructor (`strategy.cpp:102-115`); formation files must use those names.
- Kicks are chosen by the planner (`planner/action_chain_holder.cpp`, `Bhv_PlannedAction`); noise margins read the server's `playerRand()`/`ballRand()`, never a gaussian/quantized switch.
- Built sources are exactly the lists in `src/player/CMakeLists.txt` and `src/player/Makefile.am`; `planner/positioning.cpp` and two other files are not built.
- **Open the full file when:** changing decision order, adding a role or behavior, or touching kick/intercept margins.

## Overview
- Target `sample_player`: `src/player/CMakeLists.txt:1` (CMake) and `noinst_PROGRAMS` in `src/player/Makefile.am:5` (autotools). The 105 compiled `.cpp` names are identical in both files (verified by diff).
- `main_player.cpp:79-110` parses the command line, calls `agent.init()`, creates the console client, prints the agent2d copyright banner (keep it, per the comment at `:100-102`), and calls `client->run(&agent)`.
- `SamplePlayer` (`sample_player.h:37`) derives from `rcsc::PlayerAgent` and overrides `initImpl`, `actionImpl`, `communicationImpl`, the `handle*` callbacks, `createFieldEvaluator`, and `createActionGenerator`.

## Architecture
### Per-cycle decision order (`SamplePlayer::actionImpl`, `sample_player.cpp:219-316`)
1. `Strategy::instance().update(world())` and `FieldAnalyzer::instance().update(world())`; a new field evaluator and action generator are handed to `ActionChainHolder`.
2. `doPreprocess()` (`sample_player.cpp:527-637`); the first matching case returns:
   - frozen by tackle: `View_Tactical` + `Neck_TurnToBallOrScan`
   - BeforeKickOff / AfterGoal: `Bhv_CustomBeforeKickOff` to the formation position
   - own position invalid: `Bhv_Emergency`
   - ball unseen too long (`posCount` > 5, or > 10 for goalie): `Bhv_NeckBodyToBall`
   - `doShoot()` (`:644`): `Bhv_StrictCheckShoot`
   - queued intention: `doIntention()`
   - `doForceKick()` (`:669`): `Body_KickOneStep`
   - heard pass request: `doHeardPassReceive()` (`:705`): `Body_Intercept` or `Body_GoToPoint`
3. `ActionChainHolder::update(world)` builds the chain graph once per cycle (`planner/action_chain_holder.cpp:120-138`).
4. `Strategy::createRole(unum, world)` (`strategy.cpp:443`) maps the unum to a role name from the current formation. A null role prints an error and calls `setServerAlive(false)` (`sample_player.cpp:269-277`).
5. If `role->acceptExecution(world)` is true → `role->execute(this)`. The default (`soccer_role.cpp:96-105`) is true only in PlayOn.
6. Otherwise: penalty-kick mode → `Bhv_PenaltyKick`; everything else → `Bhv_SetPlay` (`setplay/bhv_set_play.cpp:74`).

### Strategy (`strategy.h`, `strategy.cpp`, singleton)
- Constructor fills `M_role_factory` (`strategy.cpp:102-115`) with Sample, Goalie, CenterBack, SideBack, DefensiveHalf, OffensiveHalf, SideHalf, SideForward, CenterForward, KeepawayKeeper, KeepawayTaker.
- Each `role_*.cpp` also self-registers with `SoccerRole::creators().autoReg(...)` (e.g. `role_sample.cpp:59`). That registry is used only if `USE_GENERIC_FACTORY` is defined, and it is commented out at `strategy.h:45`. The constructor map is what runs.
- `Strategy::read(config_dir)` (`strategy.cpp:173-283`) loads 13 formation files. `goalie-formation.conf` is never loaded (see Important Notes).
- `getFormation(wm)` (`strategy.cpp:714`) selects the set by game mode and situation: PlayOn → defense / offense / normal; kick-in and corner → `kickin-our` or `setplay-opp`; indirect free kicks, goal kicks, goalie catch, and free kicks → their matching set. See [formations-config](formations-config.instructions.md).
- `createFormation` (`strategy.cpp:289-352`) rejects unregistered role names and enforces a single goalie uniform number (`M_goalie_unum`).

### Roles (`soccer_role.h/.cpp`, `role_*.h/.cpp`)
- `SoccerRole` base: pure virtual `bool execute(rcsc::PlayerAgent*)` and virtual `acceptExecution(const WorldModel&)`.
- `RoleSample` (`role_sample.cpp:67-117`): kickable → `Bhv_PlannedAction`, falling back to `Body_HoldBall` + `Neck_ScanField`; not kickable → `Bhv_BasicMove`.
- `RoleGoalie` (`role_goalie.cpp:66-128`): catches inside its own penalty box (`agent->doCatch()`); kickable → `Body_ClearBall`; chase situation → `Bhv_GoalieChaseBall`; otherwise `Bhv_GoalieBasicMove`.
- The other roles and the two keepaway roles were checked only for the behaviors they call (`Bhv_PlannedAction`, `Bhv_BasicMove`, `Body_HoldBall`, `Body_Intercept`, `Neck_*`).

### Planner (`planner/`)
- `SamplePlayer::createActionGenerator` (`sample_player.cpp:797-847`) composes `ActGen_Shoot` (chain length ≥ 2), `ActGen_StrictCheckPass`, `ActGen_Cross`, `ActGen_ShortDribble`, and `ActGen_SelfPass` (each capped at chain length 1). `ActGen_DirectPass` and `ActGen_SimpleDribble` are commented out there but still compiled.
- Evaluator: `SampleFieldEvaluator` (`sample_field_evaluator.h/.cpp`, `sample_player.cpp:778-781`).
- `Bhv_PlannedAction::execute` (`planner/bhv_planned_action.cpp:204`) follows the first action of the best chain and sets `Neck_TurnToReceiver`. Hold chains call `Body_HoldBall`.
- Supporting pieces: `Bhv_PassKickFindReceiver`, `Bhv_NormalDribble`, `Bhv_StrictCheckShoot`, `FieldAnalyzer`, `ClearGenerator`, `CrossGenerator`.

### Basic actions (`basic_actions/`)
- Helios ships its own copies. No file includes `rcsc/action/*`; across the tree the only librcsc player-action header included is `rcsc/player/soccer_action.h`.
- Alias headers select the current implementation: `body_intercept.h:39` → `Body_Intercept2018`; `body_dribble.h:38` → `Body_Dribble2008`; `body_hold_ball.h:38` → `Body_HoldBall2008`; `body_clear_ball.h:38` → `Body_ClearBall2009`; `body_advance_ball.h:38` → `Body_AdvanceBall2009`. Call sites use the alias names.
- `kick_table.cpp` and `body_smart_kick.cpp` are referenced from the planner (`planner/bhv_pass_kick_find_receiver.cpp`, `planner/bhv_strict_check_shoot.cpp`, `planner/body_force_shoot.cpp`), and `kick_table.cpp` is also included by `sample_player.cpp:65`.

### Set play (`setplay/`)
- `Bhv_SetPlay::execute` (`setplay/bhv_set_play.cpp:74-180`) dispatches by game mode to `Bhv_SetPlayKickOff`, `KickIn`, `GoalKick`, `FreeKick`, `IndirectFreeKick`, `Bhv_GoalieFreeKick`, and `Bhv_TheirGoalKickMove`.

### Communication
- `communicationImpl()` (`sample_player.cpp:515`) calls `M_communication->execute(this)`.
- `SamplePlayer` always constructs `SampleCommunication` (`sample_player.cpp:146`). `KeepawayCommunication` is instantiated only when the server is in keepaway mode (`SamplePlayer::handleServerParam`, `sample_player.cpp:466-473`).
- `SampleCommunication::execute` returns early unless `config().useCommunication()` (`sample_communication.cpp:184-186`). `src/player.conf` sets `use_communication : on`.
- Say parsers are registered in the constructor (`sample_player.cpp:107-126`). The coach's `OpponentPlayerTypeMessage` (sent at `coach/sample_coach.cpp:690`) is parsed by `OpponentPlayerTypeMessageParser` (`sample_player.cpp:141`).

## Patterns & Conventions
- Behaviors are classes with `bool execute(rcsc::PlayerAgent*)`, called as `Bhv_X().execute( agent )` (e.g. `role_sample.cpp:116`).
- Singletons: `Strategy::instance()` / `Strategy::i()`, `FieldAnalyzer::instance()`, `ActionChainHolder::instance()`, `KickTable::instance()`.
- Server constants via a local alias: `const ServerParam & SP = ServerParam::i();` (e.g. `body_hold_ball2008.cpp:195`).
- Action labels for the librcsc dataset logger: `addActionLabel( label )` (forwarded by `PlayerAgent`); `SamplePlayer::actionImpl` adds `role:accept_execution`, `role:play_on`, `set_play`, `set_play:penalty_kick`; `doPreprocess`/`doShoot`/`doForceKick`/`doHeardPassReceive` add `pre:*` (`frozen`, `before_kick_off`, `invalid_self_pos`, `search_ball`, `intention`, `shoot`, `force_kick`, `heard_pass_receive`); `Bhv_PlannedAction::execute` adds `plan:<hold|dribble|pass|shoot|clear|move|no_action>[:<description>]` at selection and `exec:*` (`shoot`, `dribble`, `clear_ball`, `hold`, `pass`, `move`, `no_action`, `turn_to_forward`, `turn_keep_ball`) only on paths that really execute. Labels never change behavior.
- Debug output: `dlog.addText( Logger::TEAM | ROLE | ..., __FILE__": ..." )`. Categories are switched on by `debug_*` lines in `src/player.conf`.

## Integration Points
- Formations and kick table come from `config().configDir()`, set by `--config_dir` (`strategy.cpp` via `sample_player.cpp:197`). `KickTable::read(<config_dir>/kick-table)` (`sample_player.cpp:203`) is optional: no file of that name exists in the repo, and a failed read is silently skipped.
- Server and team settings come from `src/player.conf` (see [build-run-scripts](build-run-scripts.instructions.md)).

## Build & Test
- Needs C++17, librcsc, and Boost system; zlib is optional (`src/player/CMakeLists.txt:122-128`, `configure.ac:25-64`).
- Build instructions live in [build-run-scripts](build-run-scripts.instructions.md). The repository has no test directories, test files, or CI configuration.

## Important Notes
- **Noise model (verified):** helios C++ never sends `(gaussian_see)`; the string `gaussian` appears nowhere in this repository. librcsc sends it only when `gaussian_see : on` is configured (read via `--player-config`, `player_config.cpp:224`, sent at `player_agent.cpp:1367`); `src/player.conf` has no such key, and `start.sh` has no flag for it. It never reads `dist_noise_rate`, `focus_dist_noise_rate`, `land_dist_noise_rate`, or `land_focus_dist_noise_rate`. The match for `seen_dist_noise` (`planner/shoot_generator.cpp:464`) is a local variable. So the observation model is whatever the server uses by default (quantized; the server param `see_noise_free` overrides both), unless that `player.conf` key is added, and `gaussian_see` is the client-side switch (`rcssserver-denoise/src/player.cpp:187, 2387-2390`).
- **Margins use server rand parameters:** `ServerParam::playerRand()` and `ballRand()` (`rcsc/common/server_param.h:858, 888`, from the server's init params) scale own and ball velocity in kick and intercept margins: `body_hold_ball2008.cpp` (lines 228, 321, 859, 905, 974-980), `kick_table.cpp` (1433, 1519, 1633, 1761), `body_dribble2008.cpp` (298-299, 321-322, 1960-1962), `planner/bhv_planned_action.cpp` (141-142, 411-412), `planner/bhv_pass_kick_find_receiver.cpp` (181-182, 529-531), `planner/short_dribble_generator.cpp:397`. These are fixed-rate margins and do not depend on which observation model the server uses.
- **Compiled but unused:** `keepaway_communication.cpp` (used only in keepaway mode, see Communication); `actgen_direct_pass.cpp` and `actgen_simple_dribble.cpp` (commented out in `createActionGenerator`); `basic_actions/intercept_evaluator_sample.cpp` is used through `InterceptEvaluator::create("Default")` at `body_intercept2018.cpp:471`.
- **Not built (in neither CMake nor Makefile.am):** `planner/positioning.cpp` (self-references only), `basic_actions/intercept_evaluator_factory.cpp` (registration actually lives in `intercept_evaluator_sample.cpp:47-53`), `basic_actions/obsolete/body_intercept2009.cpp` (self-references only).
- **Not loaded:** `formations-*/goalie-formation.conf` is never read by `Strategy::read`.
- **Keepaway roles:** `KeepawayKeeper` and `KeepawayTaker` appear only in `formations-keeper/normal-formation.conf` and `formations-taker/normal-formation.conf` (see [formations-config](formations-config.instructions.md)).

## Deep Dives
- [observation-view-control](observation-view-control.instructions.md) — view width, neck turning, `synch_see`, count-driven scanning
- [communication-say-hear](communication-say-hear.instructions.md) — say selection, attentionto, heard-data use, coach messages
- [noise-handling-in-decisions](noise-handling-in-decisions.instructions.md) — every noise margin / `posCount` threshold, plus denoising hook points

## See Also
- [formations-config](formations-config.instructions.md) — formation JSON, sets, and loading
- [coach-trainer](coach-trainer.instructions.md) — coach and trainer agents
- [build-run-scripts](build-run-scripts.instructions.md) — build systems, start scripts, eval/ and ssil/
- [../copilot-instructions.md](../copilot-instructions.md) — repository map

## Exp5 controlled views

Normal adaptive behavior remains unchanged. The optional fixed view policy
is enforced by SamplePlayer::handleActionReady, after neck/view actions and
communication, before librcsc composes predictions/commands. Applying it only
in actionImpl is insufficient because neck actions can directly change the
view afterward. Do not move this override to handleActionEnd, which occurs
after command sending. Native synchronization/cadence rules still apply.

## Exp5 current-position forecasting during visual gaps

SamplePlayer owns/loading the model in src/player/models and installs an
observation-only callback. The selected practical policy is a 128-unit GRU
(32-cycle windows, zero hidden state per window) plus boosted-tree selector,
strict score >0.8. The score is weighted routing evidence, not a calibrated
80% correctness probability. Only current player position is output.

Gates: protocol >=19, see_no_quantization=true, finite view, no hearing payloads,
no_fade_all/no_fade_unum, PlayOn with stopped=0 and valid observer pose. Require
a prior confirmed named sighting, age 1..30, and a valid identified raw track
with positive pos count. Preserve fresh count-zero estimates. No runtime
50-metre cut is imposed; that distance is a reporting/selection objective.
Reset histories on setplay/stopped/gaps and impossible observer jumps.

Raw WM inputs remain independent of overlays, including the zero-count policy.
The encoder matches the training CSV four-decimal representation, float32
conversion, masks and first-sighting masked movement values. Read side from the
visual list: the localized record's side_ is not populated by localizePlayer.
Fullstate is inaccessible to inference and is used only by the dataset logger.

Existing seen/heard fallback paths in field_analyzer, strict/self pass,
body_dribble2008 and librcsc player interception route through decisionPos.
Other pos()/inertiaPoint() consumers already see the overlay. Preserve default
age for the first live trial; zero intentionally changes age-based behavior and
view/interception gates, but never pretends a real visual update took place.

## Exp5 display and cache-v2 handoff

PlayerGapDebug draws raw trackedPos versus used pos for every selected observer,
at handleActionEnd while overlays still exist. It supports live DebugClient,
WORLD dlog, both, or off, with an optional teammate/opponent target filter.
It never accesses fullstate or modifies model/decision data. Live mode replaces
planner drawings for a dedicated inspector and uses a bounded packet. Marker
size is fixed and is not uncertainty. Rejected proposals are text only.

The sibling cache-v2 fix clears derived vectors/lookups/kickability before
rebuild and disables identity inference on overlay refresh. The old live400-game
comparisons were affected by duplicate pointer containers. Do not conclude the
intended predictor has no gameplay benefit from those old scores. The current
corrected build passed short checks, not a new200-game performance trial.


### Half decision age
The player-gap count option also accepts half. On selected/applied forecasts it
uses max(1, floor(trackedPosCount()/2)); e.g. 1→1, 2→1, 3→1, 4→2, 7→3.
Preserve remains default. This does not modify seen/heard/raw ages, velocity,
body, or future model features, and does not turn a prediction into a sighting.
The same policy is logged as player_gap_pos_count=half.
