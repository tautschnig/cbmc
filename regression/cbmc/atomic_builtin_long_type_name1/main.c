// GCC's polymorphic atomic built-ins have an instance per type, which CBMC
// names after the type. A description of a struct type, with every member of
// every type that it contains, may take megabytes (Mesa's struct
// vk_pipeline_cache: 41 MB), so a long description is replaced by its first
// characters and a hash.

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

typedef struct object_with_a_long_tag_name_that_shares_its_first_characters_1
{
  enum colour colour;
  int value;
} object1;

typedef struct object_with_a_long_tag_name_that_shares_its_first_characters_2
{
  enum colour colour;
  long value;
} object2;

object1 x1;
object2 x2;

int main(void)
{
  object1 *p1 = &x1;
  object2 *p2 = &x2;

  // two instances, for types whose descriptions start alike
  object1 *q1 = __atomic_load_n(&p1, 5);
  object2 *q2 = __atomic_load_n(&p2, 5);
  __CPROVER_assert(q1 == &x1, "load of a pointer to the first type");
  __CPROVER_assert(q2 == &x2, "load of a pointer to the second type");

  __atomic_store_n(&p1, 0, 5);
  __CPROVER_assert(p1 == 0, "store of a pointer to the first type");
  __CPROVER_assert(p2 == &x2, "the second pointer is unchanged");

  // an instance for a type with a short description keeps its name
  int i = 0;
  __atomic_store_n(&i, 42, 5);
  __CPROVER_assert(__atomic_load_n(&i, 5) == 42, "load of an int");

  return 0;
}
