#pragma once

#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <string>
#include "../problem/action.hpp"
#include "../problem/goal.hpp"
#include "../problem/problem.hpp"
#include "../problem/visitors/fluent_collector.hpp"
#include "../util/stats.hpp"
#include <memory>
#include <optional>
#include <chrono>

namespace rantanplan {

class NumericRelaxedPlanningGraph;

/**
 * @brief AchieversAnalysis
 *
 * Maps each condition (a literal of an action's precondition, of a goal or
 * of a conditional effect's guard) to the actions that require it and to
 * the actions that can achieve it. An action achieves a condition if it
 * writes a fluent the condition reads. That over-approximates the actions
 * that can make the condition true, which is the safe side for both
 * readers: goal-relevance pruning keeps more actions, and the landmark pass
 * finds fewer landmarks.
 *
 * Across iterations of ActionPruningPass, update() re-runs the analysis on
 * the pruned problem.
 *
 * The relaxed planning graph given to the constructor and to update() is
 * used while they run, to evaluate the conditions in the initial state, and
 * is not kept.
 */
class AchieversAnalysis {
public:
    /// Pre-computed RPG data that can be passed to avoid redundant RPG computation.
    struct RPGData {
        std::unordered_map<int, int> action_first_layers;
        int layer_count = 1;
    };

    // Constructor — runs its own internal NumericRPG
    AchieversAnalysis() = delete;
    explicit AchieversAnalysis(const Problem& problem);

    // Constructor — accepts pre-computed RPG data and the built RPG they come
    // from (avoids redundant RPG computation)
    AchieversAnalysis(const Problem& problem, RPGData rpg_data,
                      const NumericRelaxedPlanningGraph& rpg);

    // Build the analysis from a problem and the built RPG of that problem
    void analyze(const Problem& problem, const NumericRelaxedPlanningGraph& rpg);

    /// Re-run the analysis on the problem left after a pruning step, with
    /// that problem's RPG data and built RPG.
    void update(const Problem& new_problem, RPGData new_rpg_data,
                const NumericRelaxedPlanningGraph& rpg);

    /**
     * @brief Compute the set of goal-relevant actions via transitive achiever closure.
     *
     * Starting from goal conditions, BFS through achiever chains:
     * each condition's achievers are relevant, and their preconditions
     * are added to the frontier. Optionally includes actions whose
     * effects modify fluents appearing in cost expressions (SDAC safety).
     *
     * @param include_cost_fluents If true, also marks as relevant any action
     *        that modifies a fluent referenced by a cost expression of
     *        any already-relevant action. Ensures optimal planning soundness
     *        under state-dependent action costs.
     * @return Set of action indices (into problem.actions()) that are goal-relevant.
     */
    std::unordered_set<size_t> compute_goal_relevant_action_indices(
        const Problem& problem, bool include_cost_fluents) const;
    
    // Access methods for preconditions
    const std::unordered_set<Action>& get_actions_requiring_precondition(ExprID precondition) const;
    const std::unordered_set<ExprID>& get_preconditions(const Action& action) const;

    // Access methods for achievers
    const std::unordered_set<Action>& get_achievers(ExprID condition) const;
    const std::unordered_set<ExprID>& get_achieved_conditions(const Action& action) const;

    // Get conditions in various shapes/forms
    const std::unordered_set<ExprID>& get_all_conditions() const;
    const std::unordered_set<ExprID>& get_pre_conditions() const;
    const std::unordered_set<ExprID>& get_goal_conditions() const;

    /// Conditions (from get_all_conditions) that may hold in the initial
    /// state: those the relaxed planning graph's interval checker does not
    /// prove false at layer 0. Exact for most conditions, since every fluent
    /// has one value there; one it cannot decide counts as holding, which
    /// only removes landmarks (the landmark pass is the only reader).
    const std::unordered_set<ExprID>& get_init_satisfied_conditions() const {
        return init_satisfied_conditions_;
    }
    
    // Output method
    void print_analysis() const;

    // Clear the analysis
    void clear();

    // ARPG layer ordering: which layer an action first becomes applicable
    int get_action_first_layer(int action_id) const;
    int get_arpg_num_layers() const { return arpg_num_layers_; }

private:
    // Map from precondition to set of actions that require it
    std::unordered_map<ExprID, std::unordered_set<Action>> precondition_to_actions_;

    // Map from action to set of preconditions it requires
    std::unordered_map<Action, std::unordered_set<ExprID>> action_to_preconditions_;

    // Map from action to the conditions guarding its conditional effects. These
    // are NOT preconditions: the action still executes when the guard is false
    // (only that effect is skipped), so they are kept OUT of
    // action_to_preconditions_ / precondition_to_actions_ / pre_conditions_,
    // which the landmark closure and init-satisfaction read as facts required
    // for the action to run. Consumed only by goal-relevance pruning, which must
    // keep the achievers of a guard when a plan relies on the guarded effect.
    std::unordered_map<Action, std::unordered_set<ExprID>> action_to_effect_conditions_;

    // Map from condition to set of actions that can achieve it (see analyze_achievers)
    std::unordered_map<ExprID, std::unordered_set<Action>> condition_to_achievers_;

    // Map from action to set of conditions it achieves (see analyze_achievers)
    std::unordered_map<Action, std::unordered_set<ExprID>> action_to_achieved_conditions_;

    // Set of goal conditions (extracted from goal expressions)
    std::unordered_set<ExprID> pre_conditions_;
    std::unordered_set<ExprID> goal_conditions_;

    // Conditional-effect guard conditions (see action_to_effect_conditions_).
    // Fed into achiever computation so pruning can find their establishers, but
    // kept out of pre_conditions_ / get_all_conditions() so the landmark and
    // init-satisfaction consumers are unaffected.
    std::unordered_set<ExprID> effect_conditions_;

    // Cached set of all conditions (computed once for performance)
    mutable std::unordered_set<ExprID> all_conditions_cache_;
    mutable bool all_conditions_cached_ = false;
    
    // The problem analysed
    const Problem* problem_;

    // RPG action layer ordering: action_id → first layer where applicable
    std::unordered_map<int, int> action_id_to_first_layer_;
    std::unordered_set<ExprID> init_satisfied_conditions_;
    int arpg_num_layers_ = 1;

    // Common initialization logic shared by both constructors
    void initialize_from_rpg_data(const Problem& problem, RPGData rpg_data,
                                  const NumericRelaxedPlanningGraph& rpg);

    // Initial-state evaluation of all collected conditions
    void compute_init_satisfied(const NumericRelaxedPlanningGraph& rpg);

    // Helper methods
    void extract_cnf_literals(ExprID eid, std::vector<ExprID>& literals);
    void process_action_preconditions(const Action& action);
    void process_action_effect_conditions(const Action& action);
    void process_goal_conditions(const Goal& goal);
    void analyze_achievers();
    std::unordered_set<ExprID> collect_fluents_in_expression(ExprID eid);
    std::unordered_set<ExprID> get_action_modified_fluents(const Action& action);
    bool fluent_sets_intersect(const std::unordered_set<ExprID>& set1, const std::unordered_set<ExprID>& set2);
};

} // namespace rantanplan