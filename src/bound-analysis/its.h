/*******************************************************************\

Module: Integer transition systems

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Integer transition systems (ITSs), the shared program model of the
/// complexity analyses of the bound-analysis module (design document
/// koat-loat-reimplementation.md, component S1).
///
/// An ITS has a set of locations with one entry location without incoming
/// transitions, a list of variables shared by all locations, and a list of
/// transitions `source -> target`. Each transition has a guard (a
/// conjunction of polynomial constraints over the pre-state), an update
/// (a polynomial per variable over the pre-state; variables without an
/// update keep their value) and a cost polynomial (default 1). Variables
/// range over the mathematical integers. Temporary variables model
/// non-determinism: they may occur in guards, updates and costs, and take
/// an arbitrary value (subject to the guard) every time the transition is
/// taken. This is the model of KoAT2 (Giesl, Lommen, Hark, Meyer, 2022,
/// Def. 2; Lommen, Meyer, Giesl, CAV 2026, Def. 2) and of LoAT (Frohn,
/// Giesl, IJCAR 2022, Sect. 2), restricted to conjunctive guards.
///
/// Additionally, each transition records
/// - the side conditions (no arithmetic overflow, no wrap-around in
///   conversions) under which it is a sound abstraction of the bit-vector
///   program it was derived from, so that CBMC's overflow checks can
///   discharge them later;
/// - the conditions of the source program that could not be expressed and
///   were dropped (over-approximating the transition);
/// - the GOTO instructions it was derived from.
/// Temporaries record why their value is unknown.

#ifndef CPROVER_BOUND_ANALYSIS_ITS_H
#define CPROVER_BOUND_ANALYSIS_ITS_H

#include <util/invariant.h>
#include <util/irep.h>
#include <util/mp_arith.h>
#include <util/source_location.h>
#include <util/std_expr.h>

#include <functional>
#include <iosfwd>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

/// Index of a variable of an itst.
using its_vart = std::size_t;
/// Index of a location of an itst.
using its_locationt = std::size_t;
/// Index of a transition of an itst.
using its_transitiont = std::size_t;

/// A multivariate polynomial with integer coefficients over ITS variables.
class its_polynomialt
{
public:
  /// A monomial, mapping each variable to its (positive) exponent. The
  /// empty monomial is 1.
  using monomialt = std::map<its_vart, std::size_t>;
  /// The terms, mapping each monomial to its (non-zero) coefficient.
  using termst = std::map<monomialt, mp_integer>;

  /// Constructs the zero polynomial.
  its_polynomialt() = default;

  /// \param value: the constant
  /// \return the constant polynomial \p value
  static its_polynomialt constant(const mp_integer &value);

  /// \param variable: an ITS variable
  /// \return the polynomial consisting of \p variable
  static its_polynomialt variable(its_vart variable);

  const termst &terms() const
  {
    return term_map;
  }

  bool is_zero() const
  {
    return term_map.empty();
  }

  /// True if the polynomial has no variables.
  bool is_constant() const;

  /// \return the value of a constant polynomial, or an empty optional
  std::optional<mp_integer> constant_value() const;

  /// \return the coefficient of the empty monomial
  mp_integer constant_term() const;

  /// \return the polynomial without its constant term
  its_polynomialt non_constant_part() const;

  /// \return the maximum total degree of a monomial; 0 for constants
  std::size_t degree() const;

  bool is_linear() const
  {
    return degree() <= 1;
  }

  /// If the polynomial is `c * v` for a variable v and c != 0, returns v.
  std::optional<its_vart> as_scaled_variable() const;

  /// Adds the variables occurring in the polynomial to \p dest.
  void collect_variables(std::set<its_vart> &dest) const;

  /// \return the variables occurring in the polynomial
  std::set<its_vart> variables() const;

  /// \return true if \p v occurs in the polynomial
  bool depends_on(its_vart v) const;

  /// Simultaneous substitution.
  /// \param substitution: replacement for some variables; other variables
  ///   are unchanged
  /// \return the polynomial with each variable replaced
  its_polynomialt
  substitute(const std::map<its_vart, its_polynomialt> &substitution) const;

  /// Renames variables.
  /// \param renaming: new index of each variable; every variable of the
  ///   polynomial must have a value
  /// \return the renamed polynomial
  its_polynomialt
  rename(const std::vector<std::optional<its_vart>> &renaming) const;

  /// \return the greatest common divisor of the coefficients of the
  ///   non-constant monomials (positive), or 0 if there are none
  mp_integer content() const;

  its_polynomialt &operator+=(const its_polynomialt &other);
  its_polynomialt &operator-=(const its_polynomialt &other);
  its_polynomialt &operator*=(const its_polynomialt &other);
  its_polynomialt &operator*=(const mp_integer &factor);
  its_polynomialt operator-() const;

  /// Exact division of every coefficient by \p divisor.
  /// \param divisor: a non-zero integer dividing every coefficient
  its_polynomialt &divide_exact(const mp_integer &divisor);

  /// Total order, used for maps and the normal form of constraints.
  int compare(const its_polynomialt &other) const;

  bool operator==(const its_polynomialt &other) const
  {
    return term_map == other.term_map;
  }

  bool operator!=(const its_polynomialt &other) const
  {
    return term_map != other.term_map;
  }

  bool operator<(const its_polynomialt &other) const
  {
    return compare(other) < 0;
  }

  /// Prints the polynomial in infix notation, e.g. `2*x*y^2 - z + 3`.
  /// \param name: printable name of each variable
  std::string to_string(const std::function<std::string(its_vart)> &name) const;

private:
  void add_term(const monomialt &monomial, const mp_integer &coefficient);

  termst term_map;
};

its_polynomialt operator+(its_polynomialt a, const its_polynomialt &b);
its_polynomialt operator-(its_polynomialt a, const its_polynomialt &b);
its_polynomialt operator*(its_polynomialt a, const its_polynomialt &b);

/// A constraint in normal form: `lhs >= bound`, `lhs <= bound` or
/// `lhs = bound`, where lhs is a polynomial without constant term whose
/// coefficients have greatest common divisor 1 and whose first term (in
/// the order of its_polynomialt::termst) has a positive coefficient. Over
/// the integers, every polynomial (in)equation `p >= q`, `p > q`, `p = q`,
/// `p <= q`, `p < q` has such a normal form, or is trivially true or false.
class its_constraintt
{
public:
  enum class kindt
  {
    /// lhs >= bound
    GE,
    /// lhs <= bound
    LE,
    /// lhs = bound
    EQ,
    /// trivially true (lhs is zero)
    TRUE,
    /// trivially false (lhs is zero)
    FALSE
  };

  /// \return the normal form of `p >= q`
  static its_constraintt ge(const its_polynomialt &p, const its_polynomialt &q);
  /// \return the normal form of `p > q`, i.e. `p >= q + 1`
  static its_constraintt gt(const its_polynomialt &p, const its_polynomialt &q);
  /// \return the normal form of `p <= q`
  static its_constraintt le(const its_polynomialt &p, const its_polynomialt &q);
  /// \return the normal form of `p < q`
  static its_constraintt lt(const its_polynomialt &p, const its_polynomialt &q);
  /// \return the normal form of `p = q`
  static its_constraintt eq(const its_polynomialt &p, const its_polynomialt &q);

  kindt kind() const
  {
    return kind_;
  }

  const its_polynomialt &lhs() const
  {
    return lhs_;
  }

  const mp_integer &bound() const
  {
    return bound_;
  }

  bool is_true() const
  {
    return kind_ == kindt::TRUE;
  }

  bool is_false() const
  {
    return kind_ == kindt::FALSE;
  }

  /// \return the constraint with lhs - bound on the left-hand side, as
  ///   `p >= 0` (first) or `p = 0` (second is true); not defined for
  ///   trivial constraints
  std::pair<its_polynomialt, bool> as_zero_comparison() const;

  /// \return the negation; for an equality this is a disjunction, so only
  ///   GE, LE, TRUE and FALSE may be negated
  its_constraintt negate() const;

  /// \return the constraint with \p substitution applied, in normal form
  its_constraintt
  substitute(const std::map<its_vart, its_polynomialt> &substitution) const;

  /// \return the constraint with variables renamed, see
  ///   its_polynomialt::rename
  its_constraintt
  rename(const std::vector<std::optional<its_vart>> &renaming) const;

  int compare(const its_constraintt &other) const;

  bool operator<(const its_constraintt &other) const
  {
    return compare(other) < 0;
  }

  bool operator==(const its_constraintt &other) const
  {
    return compare(other) == 0;
  }

  /// Prints the constraint, e.g. `x - y >= 1`.
  std::string to_string(const std::function<std::string(its_vart)> &name) const;

private:
  its_constraintt(kindt kind, its_polynomialt lhs, mp_integer bound);

  /// Normal form of `p >= 0` (strict = false) or `p = 0` (equality).
  static its_constraintt normalise(its_polynomialt p, bool equality);

  kindt kind_;
  its_polynomialt lhs_;
  mp_integer bound_;
};

/// A closed integer interval with optional end points.
struct its_intervalt
{
  std::optional<mp_integer> lower;
  std::optional<mp_integer> upper;

  bool operator==(const its_intervalt &other) const
  {
    return lower == other.lower && upper == other.upper;
  }

  /// True if lower > upper.
  bool is_empty() const
  {
    return lower.has_value() && upper.has_value() && *lower > *upper;
  }
};

/// A conjunction of constraints, kept as one interval per normalised
/// left-hand side. Adding a constraint intersects the interval, so that
/// redundant constraints over the same left-hand side are removed and
/// syntactic contradictions (such as `x >= 1` and `x <= 0`) are detected.
class its_conjunctiont
{
public:
  /// Adds \p constraint.
  /// \return false if the conjunction became unsatisfiable (by the
  ///   syntactic check described above)
  bool add(const its_constraintt &constraint);

  /// Adds all constraints of \p other.
  /// \return false if the conjunction became unsatisfiable
  bool add(const its_conjunctiont &other);

  /// True if a trivially false constraint was added or an interval became
  /// empty.
  bool is_false() const
  {
    return infeasible;
  }

  bool is_true() const
  {
    return !infeasible && intervals.empty();
  }

  /// \return the constraints, in normal form, ordered by left-hand side;
  ///   an interval [a, a] yields an equality
  std::vector<its_constraintt> constraints() const;

  /// \return the interval of \p lhs known from the conjunction alone
  its_intervalt interval(const its_polynomialt &lhs) const;

  /// An interval containing the values of \p p in every model of the
  /// conjunction in which every variable v lies in \p ranges(v). Uses the
  /// interval of p's normalised left-hand side, if present, and otherwise
  /// interval arithmetic over the terms of p (each term of degree one in
  /// one variable). Sound but incomplete.
  its_intervalt bounds(
    const its_polynomialt &p,
    const std::function<its_intervalt(its_vart)> &ranges) const;

  /// Whether every model of the conjunction in which every variable lies in
  /// its range satisfies \p constraint, by the check of bounds().
  bool implies(
    const its_constraintt &constraint,
    const std::function<its_intervalt(its_vart)> &ranges) const;

  /// \return true if any constraint mentions \p v
  bool depends_on(its_vart v) const;

  /// Removes the constraints on \p v if all constraints mentioning v have
  /// the left-hand side v alone. Then the conjunction without them is the
  /// projection of the conjunction onto the other variables, as the
  /// interval of v is not empty.
  /// \return true if \p v no longer occurs
  bool project_univariate(its_vart v);

  void collect_variables(std::set<its_vart> &dest) const;

  /// \return the conjunction with \p substitution applied
  its_conjunctiont
  substitute(const std::map<its_vart, its_polynomialt> &substitution) const;

  /// \return the conjunction with variables renamed
  its_conjunctiont
  rename(const std::vector<std::optional<its_vart>> &renaming) const;

  bool operator==(const its_conjunctiont &other) const
  {
    return infeasible == other.infeasible && intervals == other.intervals;
  }

  bool operator!=(const its_conjunctiont &other) const
  {
    return !(*this == other);
  }

  /// Prints the constraints joined by " && ", or "true".
  std::string to_string(const std::function<std::string(its_vart)> &name) const;

private:
  std::map<its_polynomialt, its_intervalt> intervals;
  bool infeasible = false;
};

/// Why a value or condition of the source program is not represented
/// exactly.
struct its_reasont
{
  enum class kindt
  {
    /// Value of an uninitialised variable
    UNINITIALISED,
    /// Non-deterministic value in the program (nondet function, input)
    NONDET,
    /// Auxiliary variable of an exact encoding (division, modulo, shifts,
    /// bit-wise operations). An equation of a guard that mentions an
    /// auxiliary variable must be satisfiable, with the bounds that the
    /// guard puts on the auxiliary variables alone, for all values of the
    /// other variables (as `x = 2*q + r, 0 <= r <= 1` is); slicing
    /// (itst::remove_irrelevant_variables) relies on this.
    AUXILIARY,
    /// Return value of a call to a function without body (an input from
    /// the environment)
    EXTERNAL,
    /// Return value or side effect of a call that was not inlined, or side
    /// effect of a call to a function without body
    CALL,
    /// Value read through a pointer, or pointer-typed condition
    POINTER,
    /// Value read from an array
    ARRAY,
    /// Floating-point value or condition
    FLOAT,
    /// Bit-wise operation
    BITWISE,
    /// Variable possibly modified by a write through a pointer
    MEMORY_WRITE,
    /// Too many case splits for one expression
    CASE_SPLIT_LIMIT,
    /// Any other expression that cannot be expressed
    UNSUPPORTED
  };

  kindt kind;
  source_locationt source_location;
  std::string description;
  /// GOTO instruction (location number) the reason stems from
  std::optional<unsigned> goto_location_number;
  /// For a dropped branch condition: whether the branch was taken
  std::optional<bool> branch_taken;

  /// False for the kinds that model genuine non-determinism, inputs from
  /// the environment, or are exact (UNINITIALISED, NONDET, EXTERNAL,
  /// AUXILIARY); true otherwise.
  bool is_precision_loss() const;

  bool operator<(const its_reasont &other) const;
  bool operator==(const its_reasont &other) const;
};

/// \return a short name of \p kind, such as "pointer"
std::string to_string(its_reasont::kindt kind);

/// A variable of an ITS.
struct its_variable_infot
{
  enum class kindt
  {
    /// A variable of the source program (parameter, local or global)
    PROGRAM,
    /// The value of a program variable at the entry of the function (a
    /// ghost copy; loopus-spec Sect. 6.3 and Q23)
    ENTRY_VALUE,
    /// A temporary variable modelling a non-deterministic value
    TEMPORARY
  };

  kindt kind = kindt::PROGRAM;
  /// Unique name within the ITS
  irep_idt name;
  /// The identifier of the GOTO symbol the variable stems from (PROGRAM,
  /// ENTRY_VALUE): the variable itself, the root of the access path of a
  /// memory location, the pointer of a terminator variable, or the object
  /// whose address an address variable holds
  irep_idt origin;
  /// For PROGRAM and ENTRY_VALUE variables: the C expression over the
  /// symbols of the GOTO program whose value the variable holds (an
  /// ENTRY_VALUE: at the point where it is copied), namely the symbol
  /// itself, the lvalue of a memory location (such as `p->f` or `a[2]`),
  /// or the address `&x` of an object. Nil if there is no such expression,
  /// as for terminator variables and the errno object.
  exprt expression = nil_exprt{};
  /// The range of the variable in every state of the source program (the
  /// range of its C type); used to discharge side conditions
  its_intervalt range;
  /// For an ENTRY_VALUE: the program variable it copies
  std::optional<its_vart> entry_value_of;
  /// For a TEMPORARY: why its value is unknown
  std::optional<its_reasont> reason;

  bool is_temporary() const
  {
    return kind == kindt::TEMPORARY;
  }
};

/// A location of an ITS.
struct its_location_infot
{
  enum class kindt
  {
    ENTRY,
    EXIT,
    /// The header of a natural loop
    LOOP_HEADER,
    /// A join point inside a loop body, added to limit the number of paths
    AUXILIARY
  };

  kindt kind = kindt::LOOP_HEADER;
  irep_idt name;
  /// The GOTO instruction (location number) of a LOOP_HEADER or AUXILIARY
  std::optional<unsigned> goto_location_number;
  source_locationt source_location;
  /// The loop headers (as ITS locations) of the natural loops that contain
  /// this location, including the location itself if it is a header
  std::set<its_locationt> loops;
};

/// A side condition of a transition: a constraint over the pre-state that
/// must hold whenever the transition is taken for the transition to be a
/// sound abstraction of the bit-vector program, e.g. that `i + 1` does not
/// exceed the largest `int`.
struct its_side_conditiont
{
  enum class kindt
  {
    SIGNED_OVERFLOW,
    UNSIGNED_OVERFLOW,
    /// Conversion to a type that cannot represent the value
    CONVERSION
  };

  kindt kind;
  its_constraintt constraint;
  source_locationt source_location;
  /// The source-level operation, e.g. "i + 1 (signed int)"
  std::string description;
  std::optional<unsigned> goto_location_number;

  bool operator<(const its_side_conditiont &other) const;
};

/// \return a short name of \p kind, such as "signed overflow"
std::string to_string(its_side_conditiont::kindt kind);

/// An assumption, other than a side condition, under which a transition is
/// a sound abstraction of the program it was derived from: that a pointer
/// operation is defined, or that a write does not modify a memory location
/// that the translation keeps track of.
struct its_assumptiont
{
  enum class kindt
  {
    /// A pointer operation has defined behaviour: a dereferenced pointer
    /// points into a live object and the access stays within its bounds,
    /// pointer arithmetic stays within the object (or one past its end),
    /// and pointers that are compared by <, <=, >, >= or subtracted point
    /// into the same object. These are obligations that CBMC's
    /// --pointer-check, --pointer-overflow-check and
    /// --pointer-primitive-check can discharge at the recorded instruction.
    VALID_POINTER,
    /// The program obeys the effective-type rule of C11 6.5p7 (strict
    /// aliasing): a write of an lvalue of scalar type T does not modify an
    /// object of a scalar type incompatible with T, unless T is a character
    /// type. Programs compiled with -fno-strict-aliasing may violate it.
    STRICT_ALIASING,
    /// Pointers of distinct origin (distinct parameters, values read from
    /// distinct memory locations, results of distinct calls) point to
    /// distinct objects. This is loopus's optimistic assumption "pointers do
    /// not alias" (loopus-spec Sect. 2.10); no check establishes it.
    NO_ALIAS
  };

  kindt kind;
  std::string description;
  source_locationt source_location;
  std::optional<unsigned> goto_location_number;
  /// The variables of the transition whose values or constraints depend on
  /// the assumption. Slicing removes the assumption when it removes all of
  /// them, unless all_variables is set.
  std::set<its_vart> variables;
  /// Whether every variable depends on the assumption, as for the
  /// assumption that a write through a pointer or at a variable index stays
  /// within its object: the alias analysis relies on it for each variable
  /// that the write leaves unchanged, and an invalid write could modify any
  /// of them. Slicing keeps such an assumption.
  bool all_variables = false;

  /// True for the assumptions that no check of the program discharges
  /// (STRICT_ALIASING, NO_ALIAS).
  bool is_optimistic() const;

  bool operator<(const its_assumptiont &other) const;
};

/// \return a short name of \p kind, such as "valid pointer"
std::string to_string(its_assumptiont::kindt kind);

/// A transition of an ITS.
struct its_transition_infot
{
  its_locationt source = 0;
  its_locationt target = 0;
  its_conjunctiont guard;
  /// Post-state value of each updated variable over the pre-state;
  /// variables without an entry are unchanged
  std::map<its_vart, its_polynomialt> update;
  its_polynomialt cost = its_polynomialt::constant(1);
  std::vector<its_side_conditiont> side_conditions;
  /// Assumptions other than side conditions (pointer validity, aliasing)
  std::vector<its_assumptiont> assumptions;
  /// Conditions of the source program that were dropped
  std::vector<its_reasont> dropped_conditions;
  /// Name of the GOTO function the transition was derived from
  irep_idt function;
  /// The GOTO instructions (location numbers) of each path this transition
  /// was derived from; several if paths were merged
  std::vector<std::vector<unsigned>> goto_paths;
  /// Source location of the first instruction of the first path
  source_locationt source_location;

  /// \return the post-state value of \p v
  its_polynomialt post_value(its_vart v) const;
};

/// Summary of how much of the source program is represented exactly.
struct its_statisticst
{
  std::size_t locations = 0;
  std::size_t transitions = 0;
  std::size_t program_variables = 0;
  std::size_t temporaries = 0;
  std::size_t loops = 0;
  std::size_t auxiliary_locations = 0;
  /// Transitions without dropped conditions that lose precision and
  /// without temporaries whose reason loses precision
  std::size_t exact_transitions = 0;
  /// Loops all of whose transitions (source and target in the loop) are
  /// exact
  std::size_t exact_loops = 0;
  /// Loops without control losses (itst::loop_control_losses)
  std::size_t control_exact_loops = 0;
  /// Loops without control losses whose sliced transitions (see
  /// itst::loop_control_losses) rely on an optimistic assumption
  std::size_t control_exact_loops_with_optimistic_assumptions = 0;
  /// Exact loops some of whose transitions (source and target in the loop)
  /// rely on an optimistic assumption (its_assumptiont::is_optimistic)
  std::size_t exact_loops_with_optimistic_assumptions = 0;
  std::size_t side_conditions = 0;
  /// Number of assumptions, summed over the transitions
  std::size_t assumptions = 0;
  /// Number of temporaries and dropped conditions per kind of reason,
  /// counting only those occurring in some transition
  std::map<its_reasont::kindt, std::size_t> reasons;

  void output(std::ostream &out) const;
};

/// An integer transition system; see the file documentation.
class itst
{
public:
  /// Adds a location; the name must not be in use.
  its_locationt add_location(its_location_infot info);

  /// Adds a variable; the name must not be in use.
  its_vart add_variable(its_variable_infot info);

  /// Adds a temporary variable named `prefix<n>` for the next free n.
  /// \param reason: why its value is unknown
  /// \param range: the range of its source type
  its_vart add_temporary(its_reasont reason, its_intervalt range);

  /// Adds a transition between existing locations, mentioning existing
  /// variables only, and updating no temporary.
  its_transitiont add_transition(its_transition_infot info);

  void set_entry(its_locationt location)
  {
    PRECONDITION(location < location_infos.size());
    entry_location = location;
  }

  void set_exit(its_locationt location)
  {
    PRECONDITION(location < location_infos.size());
    exit_location = location;
  }

  its_locationt entry() const
  {
    PRECONDITION(entry_location.has_value());
    return *entry_location;
  }

  std::optional<its_locationt> exit() const
  {
    return exit_location;
  }

  /// Name of the source function, used in output only.
  irep_idt function;

  const std::vector<its_location_infot> &locations() const
  {
    return location_infos;
  }

  const its_location_infot &location(its_locationt l) const
  {
    return location_infos.at(l);
  }

  /// Mutable access to a location; the name must not be changed.
  its_location_infot &location(its_locationt l)
  {
    return location_infos.at(l);
  }

  const std::vector<its_variable_infot> &variables() const
  {
    return variable_infos;
  }

  const its_variable_infot &variable(its_vart v) const
  {
    return variable_infos.at(v);
  }

  /// \return the variable named \p name, if any
  std::optional<its_vart> find_variable(const irep_idt &name) const;

  /// \return the location named \p name, if any
  std::optional<its_locationt> find_location(const irep_idt &name) const;

  /// The non-temporary variables in index order: the arguments of every
  /// location.
  std::vector<its_vart> state_variables() const;

  const std::vector<its_transition_infot> &transitions() const
  {
    return transition_infos;
  }

  const its_transition_infot &transition(its_transitiont t) const
  {
    return transition_infos.at(t);
  }

  /// Mutable access to transitions; callers must keep the invariants of
  /// add_transition.
  its_transition_infot &transition(its_transitiont t)
  {
    return transition_infos.at(t);
  }

  /// \return the name of \p v
  std::string variable_name(its_vart v) const
  {
    return id2string(variable_infos.at(v).name);
  }

  /// The range of \p v, for its_conjunctiont::bounds.
  its_intervalt range(its_vart v) const
  {
    return variable_infos.at(v).range;
  }

  /// Checks the invariants: the entry is set and has no incoming
  /// transitions, all transitions (including their side conditions and
  /// assumptions) refer to existing locations and variables, no temporary
  /// is updated, and no guard is trivially false.
  /// \return a description of each violation; empty if all checks pass
  std::vector<std::string> check_well_formed() const;

  /// Removes variables that cannot influence the guards or costs of any
  /// transition: the relevant variables are those occurring in a guard or
  /// a cost, closed under "occurs in the update of a relevant variable".
  /// A definition, an equation that mentions AUXILIARY temporaries which
  /// occur in no other constraint of the guard except bounds within their
  /// range (such as `x = 2*q + r` with `0 <= r <= 1` for x / 2), only makes
  /// its variables relevant if one of its auxiliary temporaries is
  /// relevant; otherwise it is removed with the bounds, which is an exact
  /// projection (see its_reasont::kindt::AUXILIARY).
  /// An ENTRY_VALUE is kept if the variable it copies is relevant.
  /// Temporaries that no longer occur are removed, as are side conditions
  /// mentioning a removed variable (they concern computations whose results
  /// do not reach a relevant variable) and assumptions all of whose
  /// variables are removed (unless its_assumptiont::all_variables is set).
  void remove_irrelevant_variables();

  /// Merges transitions with equal source, target, guard, update and cost.
  /// The merged transition keeps all side conditions, assumptions, GOTO
  /// paths and dropped conditions, except that a dropped branch condition
  /// that occurs with both branch directions is removed: the merged
  /// transition covers both branches, so the condition did not matter.
  void merge_duplicate_transitions();

  /// Adds the constraint `v >= l` for every non-temporary variable v whose
  /// range has a lower bound l = 0, and `v <= 1` if its range is [0, 1],
  /// to the guard of every transition. Such facts hold in every state of
  /// the source program; upper bounds of larger ranges are not added, as
  /// they would make every loop bounded by a constant.
  void add_range_facts();

  /// Removes the constraints on temporaries that occur in neither the
  /// update nor the cost of a transition and are constrained only by
  /// bounds on themselves (its_conjunctiont::project_univariate). This is
  /// an exact existential projection; it removes, e.g., the constraints on
  /// the value of a non-deterministic choice. If the reason of such a
  /// temporary loses precision and the constraints were more than the
  /// range of its type, the reason is recorded as a dropped condition.
  void project_temporaries();

  /// \return the temporaries occurring in transition \p t
  std::set<its_vart> temporaries_of(its_transitiont t) const;

  /// Whether transition \p t has no dropped condition and no temporary
  /// that loses precision.
  bool is_exact(its_transitiont t) const;

  /// The reasons why the loop with header \p header is not exact: the
  /// dropped conditions and the reasons of the temporaries that lose
  /// precision, of all transitions whose source and target are in the loop.
  /// \param header: a LOOP_HEADER location
  /// \return the reasons, without duplicates, ordered by its_reasont; empty
  ///   if the loop is exact
  std::vector<its_reasont> loop_losses(its_locationt header) const;

  /// The reasons why the number of iterations of the loop with header
  /// \p header may not be represented exactly: the losses that remain when
  /// the ITS is restricted to the transitions inside the loop, constraints
  /// that only restate the range of a variable are removed from their
  /// guards, and the result is sliced with respect to the guards and costs
  /// (remove_irrelevant_variables, project_temporaries,
  /// merge_duplicate_transitions). Unlike loop_losses, this ignores losses
  /// in variables that the loop does not use for its own control flow, but
  /// it also ignores losses in the values the loop is entered with.
  /// \param header: a LOOP_HEADER location
  /// \return the reasons, without duplicates, ordered by its_reasont; a
  ///   subset of loop_losses(header)
  std::vector<its_reasont> loop_control_losses(its_locationt header) const;

  /// The ITS restricted to the transitions inside the loop with header
  /// \p header and sliced, as described at loop_control_losses.
  itst loop_control_its(its_locationt header) const;

  its_statisticst statistics() const;

  /// Prints the ITS in a human-readable form (not meant to be parsed).
  void output(std::ostream &out) const;

private:
  /// The reasons of all lossy dropped conditions and temporaries of all
  /// transitions.
  std::vector<its_reasont> all_losses() const;

  /// Whether \p constraint bounds an AUXILIARY temporary within its
  /// range, and thus only restates part of its definition.
  bool is_range_bound(const its_constraintt &constraint) const;

  std::vector<its_location_infot> location_infos;
  std::map<irep_idt, its_locationt> location_index;
  std::vector<its_variable_infot> variable_infos;
  std::map<irep_idt, its_vart> variable_index;
  std::vector<its_transition_infot> transition_infos;
  std::optional<its_locationt> entry_location;
  std::optional<its_locationt> exit_location;
  std::size_t next_temporary = 0;
};

#endif // CPROVER_BOUND_ANALYSIS_ITS_H
