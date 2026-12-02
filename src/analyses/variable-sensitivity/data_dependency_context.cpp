/*******************************************************************\

Module: analyses variable-sensitivity data_dependency_context

Author: Diffblue Ltd

\*******************************************************************/

/**
 * \file
 * Maintain data dependencies as a context in the variable sensitivity domain
 */

#include <algorithm>

#include "data_dependency_context.h"

/**
 * Determine whether 'this' abstract_object has been modified in comparison
 * to a previous 'before' state.
 *
 * \param before the abstract_object_pointert to use as a reference to
 * compare against
 *
 * \return true if 'this' is considered to have been modified in comparison
 * to 'before', false otherwise.
 */
bool data_dependency_contextt::has_been_modified(
  const abstract_object_pointert &before) const
{
  if(this->write_location_contextt::has_been_modified(before))
    return true;

  auto cast_before =
    std::dynamic_pointer_cast<const data_dependency_contextt>(before);

  if(!cast_before)
  {
    // The other context is not something we understand, so must assume
    // that the abstract_object has been modified
    return true;
  }

  // Check whether the data dependencies have changed as well. Sets that are
  // shared are equal.
  return (cast_before->data_deps != data_deps &&
          *cast_before->data_deps != *data_deps) ||
         (cast_before->data_dominators != data_dominators &&
          *cast_before->data_dominators != *data_dominators);
}

/**
 * Insert the given set of data dependencies into the data dependencies set
 * for this data_dependency_context object.
 *
 * \param dependencies the set of dependencies to add
 * \return a new data_dependency_context if new dependencies were added,
 * or 'this' if no addtional dependencies were added.
 */
abstract_object_pointert data_dependency_contextt::insert_data_deps(
  const locations_ptrt &dependencies) const
{
  // If this is the first write to the context then it is also used as
  // the initial set of data dependency dominators as well.
  const bool first_write = data_deps->empty();

  auto new_data_deps = location_union(data_deps, dependencies);

  // If there are no new dependencies to add, just return
  if(new_data_deps == data_deps)
    return shared_from_this();

  const auto &result =
    std::dynamic_pointer_cast<data_dependency_contextt>(mutable_clone());

  result->data_deps = new_data_deps;

  if(first_write)
  {
    // If this was the first insertion of any dependencies, then these
    // data dependencies are also data dominators as well
    result->data_dominators = location_union(data_dominators, dependencies);
  }
  return result;
}

context_abstract_objectt::context_abstract_object_ptrt
data_dependency_contextt::update_location_context_internal(
  const locations_ptrt &locations) const
{
  auto result =
    std::dynamic_pointer_cast<data_dependency_contextt>(mutable_clone());
  result->set_last_written_locations(locations);
  result->set_data_deps(locations);
  return result;
}

/**
 * Set the given set of data dependencies for this data_dependency_context
 * object.
 *
 * \param dependencies the set of dependencies to set
 */
void data_dependency_contextt::set_data_deps(const locations_ptrt &dependencies)
{
  PRECONDITION(dependencies != nullptr);

  // If this is the first write to the context then it is also used as
  // the initial set of data dependency dominators as well.
  if(data_deps->empty())
    data_dominators = dependencies;

  data_deps = dependencies;
}

/**
 * A helper function to evaluate writing to a component of an
 * abstract object. More precise abstractions may override this to
 * update what they are storing for a specific component.
 *
 * \param environment the abstract environment
 * \param ns the current namespace
 * \param stack the remaining stack of expressions on the LHS to evaluate
 * \param specifier the expression uses to access a specific component
 * \param value the value we are trying to write to the component
 * \param merging_write if true, this and all future writes will be merged
 * with the current value
 *
 * \return the abstract_objectt representing the result of writing
 * to a specific component.
 */
abstract_object_pointert data_dependency_contextt::write(
  abstract_environmentt &environment,
  const namespacet &ns,
  const std::stack<exprt> &stack,
  const exprt &specifier,
  const abstract_object_pointert &value,
  bool merging_write) const
{
  auto updated_parent =
    std::dynamic_pointer_cast<data_dependency_contextt>(mutable_clone());
  const auto cast_value =
    std::dynamic_pointer_cast<const data_dependency_contextt>(value);

  updated_parent->set_data_deps(cast_value->data_deps);

  return updated_parent->write_location_contextt::write(
    environment, ns, stack, specifier, value, merging_write);
}

/**
 * Create a new abstract object that is the result of merging this abstract
 * object with a given abstract_object
 *
 * \param other the abstract object to merge with
 * \param widen_mode: Indicates if this is a widening merge
 *
 * \return the result of the merge, or 'this' if the merge would not change
 * the current abstract object
 */
abstract_object_pointert data_dependency_contextt::merge(
  const abstract_object_pointert &other,
  const widen_modet &widen_mode) const
{
  auto cast_other =
    std::dynamic_pointer_cast<const data_dependency_contextt>(other);

  if(cast_other)
  {
    const auto merged_parent =
      std::dynamic_pointer_cast<const data_dependency_contextt>(
        this->write_location_contextt::merge(other, widen_mode));

    return combine(cast_other, merged_parent);
  }

  return abstract_objectt::merge(other, widen_mode);
}

abstract_object_pointert
data_dependency_contextt::meet(const abstract_object_pointert &other) const
{
  auto cast_other =
    std::dynamic_pointer_cast<const data_dependency_contextt>(other);

  if(cast_other)
  {
    const auto meet_parent =
      std::dynamic_pointer_cast<const data_dependency_contextt>(
        this->write_location_contextt::meet(other));

    return combine(cast_other, meet_parent);
  }

  return abstract_objectt::meet(other);
}

abstract_object_pointert data_dependency_contextt::combine(
  const data_dependency_context_ptrt &other,
  const data_dependency_context_ptrt &parent) const
{
  const auto updated_parent =
    std::dynamic_pointer_cast<const data_dependency_contextt>(
      parent->insert_data_deps(other->data_deps));

  const auto &result = std::dynamic_pointer_cast<data_dependency_contextt>(
    updated_parent->mutable_clone());

  // On a merge, data_dominators are the intersection of this object and the
  // other object. In other words, the dominators at this merge point are
  // those dominators that exist in all possible execution paths to this
  // merge point.
  result->data_dominators =
    location_intersection(data_dominators, other->data_dominators);

  // It is critically important that we only return a newly constructed result
  // abstract object *iff* the data has actually changed, otherwise AI may
  // never reach a fixpoint
  bool value_change = get_child() != result->get_child();
  if(value_change || has_been_modified(result))
    return result;
  else
    return shared_from_this();
}

/**
 * Helper function for abstract_objectt::abstract_object_merge to perform any
 * additional actions after the base abstract_object_merge has completed its
 * actions but immediately prior to it returning. As such, this function gives
 * the ability to perform additional work for a merge.
 *
 * For the dependency context, this additional work is the tracking of
 * last_written_locations across the merge
 *
 * \param other the object to merge with this
 *
 * \return the result of the merge
 */
abstract_object_pointert
data_dependency_contextt::abstract_object_merge_internal(
  const abstract_object_pointert &other) const
{
  auto other_context =
    std::dynamic_pointer_cast<const data_dependency_contextt>(other);

  if(other_context)
  {
    const auto merged_parent =
      std::dynamic_pointer_cast<const data_dependency_contextt>(
        this->write_location_contextt::abstract_object_merge_internal(other));

    return merged_parent->insert_data_deps(other_context->data_deps);
  }
  return shared_from_this();
}

/**
 * Return the set of data dependencies associated with this node
 *
 * \return set of data dependencies
 */
const context_abstract_objectt::locationst &
data_dependency_contextt::get_data_dependencies() const
{
  return *data_deps;
}

/**
 * Return the set of data dominators associated with this node
 *
 * \return set of data dominators
 */
const context_abstract_objectt::locationst &
data_dependency_contextt::get_data_dominators() const
{
  return *data_dominators;
}

/// Output the location numbers of \p locations in descending order.
/// \param out: the stream to write to
/// \param locations: the locations to output
static void output_location_numbers(
  std::ostream &out,
  const std::set<goto_programt::const_targett, goto_programt::target_less_than>
    &locations)
{
  std::set<unsigned, std::greater<unsigned>> location_numbers;
  for(const auto &location : locations)
    location_numbers.insert(location->location_number);

  bool comma = false;
  for(const auto location_number : location_numbers)
  {
    out << (comma ? ", " : "") << location_number;
    comma = true;
  }
}

void data_dependency_contextt::output(
  std::ostream &out,
  const class ai_baset &ai,
  const namespacet &ns) const
{
  this->write_location_contextt::output(out, ai, ns);

  out << "[Data dependencies: ";
  output_location_numbers(out, *data_deps);
  out << ']';

  out << "[Data dominators: ";
  output_location_numbers(out, *data_dominators);
  out << ']';
}
