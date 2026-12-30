/* Build this twice. Only the executable's references to probe() must
   reach another object. Its other definitions can preempt the DSO. */
#ifdef LIBRARY
#define PUBLIC __attribute__((visibility("default")))
#define LOCAL_BIND __attribute__((visibility("protected")))
PUBLIC int number = 3;
PUBLIC int value(void) { return 5; }
LOCAL_BIND int fixed_number = 7;
LOCAL_BIND int fixed_value(void) { return 11; }
int implicit = 13;

int *const address = &number;
int (*const operation)(void) = value;

PUBLIC int probe(void) {
    if (address != &number || operation != value || operation() != value())
        return -1;
    return *address + value() + fixed_number + fixed_value() + implicit;
}
#else
int probe(void);
int number = 30;
int value(void) { return 50; }
int fixed_number = 70;
int fixed_value(void) { return 110; }
int implicit = 130;

int main(void) {
    return probe() != OBJECT + FUNCTION + 7 + 11 + 13;
}
#endif
