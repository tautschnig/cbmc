/*******************************************************************\

Module: Performance findings: fields and access paths

Author: Michael Tautschnig

\*******************************************************************/

/// \file
/// Performance findings: fields and access paths.
///
/// Field-based effects describe the memory a function writes or reads by
/// the members of struct and union types it accesses (`_xmlNode.content`,
/// `Curl_llist_element.next`), independently of which object is accessed.
/// Writes to different members cannot modify the same memory, except where
/// the program accesses a member through a pointer that does not have the
/// member's struct type: through the member's address (`&s->len`, or an
/// array member that decays to a pointer), or through a pointer cast
/// between two struct types. Members whose address is taken are therefore
/// tracked model-wide (perf_type_factst::address_taken), and struct types
/// that are cast to each other are merged into one class.
///
/// Access paths name the objects that a function's facts are about, relative
/// to the objects its parameters point to (`p0->state.httphdrs.head`), so
/// that a caller can substitute its arguments.

#ifndef CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_PATH_H
#define CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_PATH_H

#include <util/irep.h>
#include <util/mp_arith.h>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

class exprt;
class namespacet;
class typet;

/// A member of a struct or union type, used as an abstract memory location.
struct perf_fieldt
{
  /// The identifier of the struct or union tag, e.g. `tag-_xmlNode`.
  irep_idt tag;
  /// The member; empty means all members of the type (a write of the whole
  /// object, or any member of a union).
  irep_idt member;

  bool operator<(const perf_fieldt &other) const
  {
    return tag < other.tag || (tag == other.tag && member < other.member);
  }
  bool operator==(const perf_fieldt &other) const
  {
    return tag == other.tag && member == other.member;
  }

  /// \return e.g. `_xmlNode.content` or `_xmlNode.*`
  std::string to_string() const;

  /// \return the field that stands for any member of any type, used when
  ///   there are too many to list
  static perf_fieldt any()
  {
    return perf_fieldt{};
  }
};

/// Facts about the types of a whole program (or of several models, when
/// summaries of other models are loaded) that field-based effects depend on.
class perf_type_factst
{
public:
  /// Members of non-struct type whose address is taken somewhere
  /// (explicitly, or by an array member decaying to a pointer). A write
  /// through a pointer to a scalar may modify such a member.
  std::set<perf_fieldt> address_taken;

  /// Record that pointers to struct or union types \p a and \p b are cast to
  /// each other, so that their members may overlap.
  void merge(const irep_idt &a, const irep_idt &b);

  /// \return the representative of the class of tag \p tag
  irep_idt representative(const irep_idt &tag) const;

  /// \return the pairs of tags merged so far (for serialisation)
  const std::map<irep_idt, irep_idt> &merged() const
  {
    return parent;
  }

  /// \param written: a field written
  /// \param read: a field read
  /// \return true if a write to \p written may modify \p read
  bool overlaps(const perf_fieldt &written, const perf_fieldt &read) const;

  /// \return true if member \p field (or a member of the same name in a
  ///   struct type of the same class) has its address taken
  bool is_address_taken(const perf_fieldt &field) const;

  /// Collect address-taken members and pointer casts between struct types
  /// in \p expr.
  void collect(const exprt &expr, const namespacet &ns);

  /// Integer constants stored in integer members (the default values of
  /// configuration limits and fixed capacities): by member and, for an
  /// element of an array member at a constant index, by that index (-1 for
  /// a scalar member or another index). Values of at most 0, and the
  /// largest value of the member's type (`UINT_MAX`, `INT_MAX`: "unset" or
  /// "unlimited"), are not recorded.
  std::map<perf_fieldt, std::map<mp_integer, std::set<mp_integer>>>
    assigned_constants;

  /// Integer members that some assignment computes from their own value
  /// (`m = m * 2`, `m += n`): counters and capacities that grow, not
  /// configuration values.
  std::set<perf_fieldt> self_updated;

  /// At most this many values are recorded per member and index.
  static const std::size_t max_assigned_constants = 16;

  /// Record the constants that assigning \p rhs to \p lhs stores in an
  /// integer member (both cases of a conditional expression).
  void
  collect_assignment(const exprt &lhs, const exprt &rhs, const namespacet &ns);

  /// Record the elements that copying (memcpy) the constant global array
  /// \p source points to into \p destination, an array member, stores in
  /// it (`memcpy(db->aLimit, aHardLimit, sizeof(db->aLimit))`).
  void collect_copy(
    const exprt &destination,
    const exprt &source,
    const namespacet &ns);

  /// Record \p value for \p field at \p index (see assigned_constants).
  void add_constant(
    const perf_fieldt &field,
    const mp_integer &index,
    const mp_integer &value);

  /// \param tags: struct and union tags
  /// \return the facts about the members of \p tags and of the tags merged
  ///   with them (with the merges of their classes), for a summary file
  ///   that describes only some types (an interface summary)
  perf_type_factst restricted(const std::set<irep_idt> &tags) const;

private:
  /// Union-find over tags, as parent links (absent: a root).
  std::map<irep_idt, irep_idt> parent;
};

/// \param member: a member expression
/// \param ns: the namespace
/// \return the field accessed by \p member; for union members, all members
///   of the union
std::optional<perf_fieldt>
perf_member_field(const exprt &member, const namespacet &ns);

/// \param type: a type
/// \param ns: the namespace
/// \return the fields written by a write of an object of type \p type as a
///   whole: all members of its struct or union type and of the struct or
///   union types embedded in it; empty if \p type is not a struct or union
std::set<perf_fieldt>
perf_whole_object_fields(const typet &type, const namespacet &ns);

/// One step of an access path: dereference the current pointer value (if
/// `dereference`), then select a member (if `field` is not empty).
struct perf_path_stept
{
  bool dereference = false;
  /// The member selected; empty tag and member if the step only
  /// dereferences (the whole object pointed to).
  perf_fieldt field;

  bool operator<(const perf_path_stept &other) const
  {
    return dereference < other.dereference ||
           (dereference == other.dereference && field < other.field);
  }
  bool operator==(const perf_path_stept &other) const
  {
    return dereference == other.dereference && field == other.field;
  }
};

/// An access path: an object followed by steps. In summaries the object is
/// the one a parameter points to (`p0->content` is `(*p0).content`); in the
/// detectors it may also be what a local variable points to, or the
/// variable itself.
struct perf_patht
{
  enum class roott
  {
    /// The object parameter `parameter` points to.
    PARAMETER,
    /// The object variable `variable` points to.
    POINTEE,
    /// The variable `variable` itself.
    VARIABLE,
    /// The global variable (static lifetime) `variable` itself: the same
    /// object in every function, so summaries pass it through calls
    /// unchanged.
    GLOBAL
  };
  roott root = roott::PARAMETER;
  std::size_t parameter = 0;
  irep_idt variable;
  std::vector<perf_path_stept> steps;
  /// GLOBAL: through how many calls summaries have lifted the fact that
  /// has this path (not part of the path's identity; see
  /// perf_max_global_depth).
  std::size_t depth = 0;

  /// Paths longer than this are not represented.
  static const std::size_t max_steps = 5;

  /// Append \p step; a dereference of the whole object followed by a member
  /// selection becomes one step.
  /// \return false if the path would be too long
  bool append(const perf_path_stept &step);

  /// \return the path with \p step appended, if not too long
  std::optional<perf_patht> operator+(const perf_path_stept &step) const;

  /// \return the field of the last step, if it selects a member
  std::optional<perf_fieldt> last_field() const;

  /// \return the fields of all member selections of the path that are
  ///   followed by a dereference: the pointers that are loaded to reach the
  ///   end of the path
  std::set<perf_fieldt> loaded_fields() const;

  /// \return the path as text, e.g. `p0->state.httphdrs.head`, using
  ///   \p root_text for the root if given
  std::string to_string(const std::string &root_text = {}) const;

  bool operator<(const perf_patht &other) const;
  bool operator==(const perf_patht &other) const;
};

/// \param callee_path: a path rooted at a parameter of a callee, or at a
///   global (returned unchanged)
/// \param argument: the path of the object the call's argument for that
///   parameter points to
/// \return \p callee_path in terms of the caller, if not too long
std::optional<perf_patht>
perf_substitute(const perf_patht &callee_path, const perf_patht &argument);

/// Facts about paths rooted at globals are lifted through at most this many
/// calls: a global is the same object in every function, so without a bound
/// every caller would inherit the global facts of all its callees (bash's
/// summaries grew from 20 MB to 120 MB). The loop of an F7 finding over a
/// global must then be at most this many calls above the function that
/// walks or grows the global.
static const std::size_t perf_max_global_depth = 2;

/// \return true if \p path may appear in a summary: rooted at a parameter
///   or at a global
inline bool perf_summary_root(const perf_patht &path)
{
  return path.root == perf_patht::roott::PARAMETER ||
         path.root == perf_patht::roott::GLOBAL;
}

#endif // CPROVER_GOTO_ANALYZER_PERF_FINDINGS_PERF_PATH_H
