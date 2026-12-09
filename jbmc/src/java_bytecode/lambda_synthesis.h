/*******************************************************************\

Module: Java lambda code synthesis

Author: Diffblue Ltd.

\*******************************************************************/

/// \file
/// Java lambda code synthesis

#ifndef CPROVER_JAVA_BYTECODE_LAMBDA_SYNTHESIS_H
#define CPROVER_JAVA_BYTECODE_LAMBDA_SYNTHESIS_H

#include <util/irep.h>

#include <java_bytecode/java_bytecode_parse_tree.h>
#include <java_bytecode/synthetic_methods_map.h>

#include <set>

class message_handlert;
class codet;
class symbol_table_baset;

irep_idt lambda_synthetic_class_name(
  const irep_idt &method_identifier,
  std::size_t instruction_address);

void create_invokedynamic_synthetic_classes(
  const irep_idt &method_identifier,
  const java_bytecode_parse_treet::methodt::instructionst &instructions,
  symbol_table_baset &symbol_table,
  synthetic_methods_mapt &synthetic_methods,
  message_handlert &message_handler);

/// Create invokedynamic synthetic constructor
codet invokedynamic_synthetic_constructor(
  const irep_idt &function_id,
  symbol_table_baset &symbol_table,
  message_handlert &message_handler);

/// Create invokedynamic synthetic method
codet invokedynamic_synthetic_method(
  const irep_idt &function_id,
  symbol_table_baset &symbol_table,
  message_handlert &message_handler);

/// The classes whose methods the method that invokedynamic_synthetic_method
/// creates for a lambda calls to box or unbox its arguments or its return
/// value: for example `java.lang.Number`, for `Number.longValue()`, if an
/// implementation method that takes a `long` implements the interface method
/// `void accept(Object)`, or `java.lang.Long`, for `Long.valueOf(long)`, if
/// one that returns a `long` implements `Object get()`. At run time the JVM's
/// LambdaMetafactory makes these conversions, so the class file of the class
/// that creates the lambda need not refer to these classes.
/// \param interface_method_type: type of the functional interface's method
///   (the first static argument of the bootstrap method)
/// \param lambda_method_handle: the implementation method
/// \return the names of the classes, such as `java.lang.Number`
std::set<irep_idt> lambda_boxing_class_refs(
  const java_method_typet &interface_method_type,
  const java_bytecode_parse_treet::classt::lambda_method_handlet
    &lambda_method_handle);

#endif // CPROVER_JAVA_BYTECODE_LAMBDA_SYNTHESIS_H
