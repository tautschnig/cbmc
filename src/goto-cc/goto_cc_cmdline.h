/*******************************************************************\

Module: Command line interpretation for goto-cc

Author: Daniel Kroening

Date:   April 2010

\*******************************************************************/

/// \file
/// Command line interpretation for goto-cc

#ifndef CPROVER_GOTO_CC_GOTO_CC_CMDLINE_H
#define CPROVER_GOTO_CC_GOTO_CC_CMDLINE_H

#include <util/cmdline.h>

#include <initializer_list>

class goto_cc_cmdlinet:public cmdlinet
{
public:
  ~goto_cc_cmdlinet();

  using cmdlinet::parse;
  virtual bool parse(int argc, const char **argv)=0;

  static bool in_list(const char *option, const char **list);

  // never fails, will add if not found
  std::size_t get_optnr(const std::string &option);

  /// Set option \p option to \p value.
  void set(const std::string &opt, const char *value) override
  {
    set(opt, std::string{value});
  }

  void set(const std::string &opt, const std::string &value) override
  {
    std::size_t nr=get_optnr(opt);
    options[nr].isset=true;
    options[nr].values.push_back(value);
    record_position(nr);
  }

  void set(const std::string &opt, bool value = true) override
  {
    const std::size_t nr = get_optnr(opt);
    options[nr].isset = value;
    record_position(nr);
  }

  /// Return the value of the last occurrence of \p option. GCC and the GNU
  /// binutils use the last value given for an option that takes a single
  /// value (such as `-o`), whereas \ref cmdlinet::value_opt returns the first
  /// one.
  /// \param option: short option, such as `'o'`
  /// \return the value, or an empty optional if \p option was not given
  std::optional<std::string> last_value(char option) const;

  /// Return the value of the last occurrence of \p option.
  /// \param option: long option without leading dashes, such as `"std"`
  /// \return the value, or an empty optional if \p option was not given
  std::optional<std::string> last_value(const char *option) const;

  /// Of the mutually exclusive \p alternatives (for example, `"m32"` and
  /// `"m64"`), return the one given last on the command line, as that is
  /// the one that takes effect.
  /// \param alternatives: long options without leading dashes
  /// \return the option given last, or an empty optional if none of them was
  ///   given
  std::optional<std::string>
  last_given(std::initializer_list<const char *> alternatives) const;

  // This lets you distinguish input file name arguments
  // from others, but is otherwise identical to the
  // original command line.

  struct argt
  {
  public:
    argt():is_infile_name(false) { }
    explicit argt(const std::string &_arg):is_infile_name(false), arg(_arg) { }
    bool is_infile_name;
    std::string arg;
  };

  typedef std::list<argt> parsed_argvt;
  parsed_argvt parsed_argv;

  bool have_infile_arg() const;

  std::string stdin_file;

protected:
  void add_arg(const std::string &arg)
  {
    parsed_argv.push_back(argt(arg));
  }

  void add_infile_arg(const std::string &arg);

private:
  /// For each option number, the position (counting the calls to `set`) at
  /// which the option was last set; 0 if it was never set.
  std::vector<std::size_t> positions;
  std::size_t number_of_options_set = 0;

  void record_position(std::size_t optnr)
  {
    if(positions.size() <= optnr)
      positions.resize(optnr + 1, 0);
    positions[optnr] = ++number_of_options_set;
  }
};

#endif // CPROVER_GOTO_CC_GOTO_CC_CMDLINE_H
