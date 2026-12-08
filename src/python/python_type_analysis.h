/*******************************************************************\

Module: Python front end: a sound type analysis of a module

Author: CBMC contributors

\*******************************************************************/

/// \file
/// A sound type analysis of a Python module, an abstract interpretation
/// over its JSON AST (plan section 16.3). Each analysed load and call gets
/// the set of kinds of value it can have; the converter reads them as the
/// "_ty" member of the node (narrow_by_type_analysis,
/// view_by_type_analysis). A port of
/// scripts/python_type_analysis/tyan.py, which is its reference.

#ifndef CPROVER_PYTHON_PYTHON_TYPE_ANALYSIS_H
#define CPROVER_PYTHON_PYTHON_TYPE_ANALYSIS_H

#include <util/json.h>

#include <cstddef>
#include <string>
#include <utility>
#include <vector>

/// Analyse \p module_ast and attach to every analysed expression node
/// whose set holds no "any" the member "_ty": the sorted kinds of value it
/// can have (int, float, bool, str, None, bytes, complex, list, tuple,
/// dict, set, iter, gen, inst, class, module, callable).
/// \param module_ast: the module, annotated in place
/// \param main_module: the program's main module. Another module is
///   analysed alone: what it defines at module level may be called and
///   rebound from other modules, so its functions take anything and its
///   globals may hold anything.
/// \return the number of nodes annotated
std::size_t python_type_analysis(jsont &module_ast, bool main_module);

/// Analyse the main module \p main_ast with the user modules it imports,
/// \p modules (by their dotted names), as one program: the imports
/// between them are followed, and what they define does not escape.
/// \return the number of nodes annotated, in all of them
std::size_t python_type_analysis_program(
  jsont &main_ast,
  const std::vector<std::pair<std::string, jsont *>> &modules);

#endif // CPROVER_PYTHON_PYTHON_TYPE_ANALYSIS_H
