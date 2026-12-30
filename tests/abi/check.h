/* Each check is on one line and each case is shorter than 120 lines.
   The runner can map a failing process status back to its source. */
#define CHECK(test) do { if (!(test)) return __LINE__; } while (0)
