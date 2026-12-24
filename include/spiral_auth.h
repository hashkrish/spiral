#ifndef SPIRAL_AUTH_H
#define SPIRAL_AUTH_H

/* Password check for the built-in lock screen. Runs in its own process
 * (`spiral --auth-helper`) so PAM never executes inside the compositor.
 * Reads the password from stdin and writes '1' to stdout on success. */
int spiral_auth_helper(void);

#endif /* SPIRAL_AUTH_H */
