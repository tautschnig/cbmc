// An anonymous struct or union type has a tag named after a description of
// the type, which may take megabytes when it contains other struct and
// enumerated types (Mesa's broadcom and imagination Vulkan drivers: tags of
// 42 MB). A long description is replaced by its first characters and a hash.

enum colour
{
  COLOUR_NUMBER_0,
  COLOUR_NUMBER_1,
  COLOUR_NUMBER_2,
  COLOUR_NUMBER_3,
  COLOUR_NUMBER_4,
  COLOUR_NUMBER_5,
  COLOUR_NUMBER_6,
  COLOUR_NUMBER_7,
  COLOUR_NUMBER_8,
  COLOUR_NUMBER_9,
  COLOUR_NUMBER_10,
  COLOUR_NUMBER_11,
  COLOUR_NUMBER_12,
  COLOUR_NUMBER_13,
  COLOUR_NUMBER_14,
  COLOUR_NUMBER_15,
  COLOUR_NUMBER_16,
  COLOUR_NUMBER_17,
  COLOUR_NUMBER_18,
  COLOUR_NUMBER_19,
  COLOUR_NUMBER_20,
  COLOUR_NUMBER_21,
  COLOUR_NUMBER_22,
  COLOUR_NUMBER_23,
  COLOUR_NUMBER_24,
  COLOUR_NUMBER_25,
  COLOUR_NUMBER_26,
  COLOUR_NUMBER_27,
  COLOUR_NUMBER_28,
  COLOUR_NUMBER_29,
  COLOUR_NUMBER_30,
  COLOUR_NUMBER_31,
  COLOUR_NUMBER_32,
  COLOUR_NUMBER_33,
  COLOUR_NUMBER_34,
  COLOUR_NUMBER_35,
  COLOUR_NUMBER_36,
  COLOUR_NUMBER_37,
  COLOUR_NUMBER_38,
  COLOUR_NUMBER_39,
  COLOUR_NUMBER_40,
  COLOUR_NUMBER_41,
  COLOUR_NUMBER_42,
  COLOUR_NUMBER_43,
  COLOUR_NUMBER_44,
  COLOUR_NUMBER_45,
  COLOUR_NUMBER_46,
  COLOUR_NUMBER_47,
  COLOUR_NUMBER_48,
  COLOUR_NUMBER_49,
  COLOUR_NUMBER_50,
  COLOUR_NUMBER_51,
  COLOUR_NUMBER_52,
  COLOUR_NUMBER_53,
  COLOUR_NUMBER_54,
  COLOUR_NUMBER_55,
  COLOUR_NUMBER_56,
  COLOUR_NUMBER_57,
  COLOUR_NUMBER_58,
  COLOUR_NUMBER_59,
  COLOUR_NUMBER_60,
  COLOUR_NUMBER_61,
  COLOUR_NUMBER_62,
  COLOUR_NUMBER_63
};

// two anonymous types whose descriptions start alike
typedef struct
{
  enum colour first;
  enum colour second;
  int value;
} pair_int;

typedef struct
{
  enum colour first;
  enum colour second;
  long value;
} pair_long;

pair_int a;
pair_long b;

int main(void)
{
  a.value = 1;
  b.value = 2;
  a.first = COLOUR_NUMBER_63;
  __CPROVER_assert(a.value == 1, "first type");
  __CPROVER_assert(b.value == 2, "second type");
  __CPROVER_assert(sizeof(b.value) == sizeof(long), "distinct types");
  __CPROVER_assert(a.first == COLOUR_NUMBER_63, "enumerated member");
  return 0;
}
