*********************************************************Design and Immplementation*******************************************************

This program is a C-based interpreter for the .flow language, designed to replicate the core process management and I/O redirection capabilities of a Unix shell. The design is split into two main phases: Parsing and Execution.

1. Parsing Phase

The parse_file() function acts as the "blueprint reader" It reads the .flow file line-by-line and translates it into an in-memory graph.

Component Struct: A single-sized struct is used to store all components. It contains common fields (like name) and a union of fields specific to each component type.

ComponentType Enum: An enum (e.g., TYPE_NODE, TYPE_PIPE) is used to tag each component struct. This tag tells the execution engine which logic to use.

Global Graph: All parsed components are stored in a global array, g_graph, which acts as the blueprint for the execution phase and to avoid cyclic dependency.

2. Execution Phase

Execution is handled by a set of recursive functions, with execute_target() as the central "dispatcher."

execute_target(): This is the main recursive function. It finds a component by name, checks for circular dependencies (using a g_visiting array), and then uses a switch statement on the component's type to call the correct "specialist" function.

execute_node() (The Worker): This function runs a single command using the standard fork-exec-wait pattern:

fork(): Clones the current process.

Child Process: Uses dup2() to rewire its stdin, stdout, and stderr to the file descriptors it was given by its parent. It then calls execvp() (using the sh -c trick) to replace itself with the new command (e.g., ls or wc).

Parent Process: Calls waitpid() to pause and wait for the child to complete.

execute_pipe(): This is the most complex function. It creates a "tube" using pipe() and then fork()s two children:

The "from" child (e.g., ls) has its stdout rewired to the pipe's write-end.

The "to" child (e.g., wc) has its stdin rewired to the pipe's read-end.

The parent closes both ends of the pipe and waits for both children to finish.

Other Specialists:

execute_concatenate() simply calls execute_target in a loop. The waitpid() in execute_node guarantees the parts run sequentially.

execute_stderr() works by re-routing the child's stderr to its own stdout and sending the child's original stdout to /dev/null.

file (Extra Credit) is handled within execute_pipe by using open() to get a file descriptor and passing it as the new stdin_fd or stdout_fd instead of creating a pipe().


***********************************************************Assumptions***********************************************************

1. It assumes the input .flow file follows the exact format specified in the assignment (e.g., key=value, blank lines between components).

2. It assumes component names (node=, pipe=, etc.) and attribute names (command=, from=, etc.) are spelled correctly.

3. It assumes there are no syntax errors like missing = signs or invalid characters.

4. It assumes component names are unique.

5. It assumes the input .flow file follows the exact format specified in the assignment (e.g., key=value, blank lines between components).

6. It assumes component names (node=, pipe=, etc.) and attribute names (command=, from=, etc.) are spelled correctly.

7. It assumes there are no syntax errors like missing = signs or invalid characters.

8. It assumes component names are unique.

9. It assumes the program runs on a POSIX-compliant operating system (like Linux, macOS, or WSL) that provides the necessary system calls (fork, execvp, pipe, dup2, waitpid, open).

10. It assumes the /bin/sh shell exists and can execute command strings passed via the -c option.

11. It assumes the special file /dev/null exists and is writable (for the stderr component).

12. It assumes the .flow file will not define more than MAX_COMPONENTS (100) total components.

13.It assumes no single command string will exceed MAX_CMD_LEN (256) characters.

14. It assumes no concatenate component will have more than MAX_PARTS (10) parts.

15. It assumes the system() function is not allowed, relying instead on fork and execvp.

16. It assumes that waitpid() in execute_node is sufficient to ensure sequential execution for concatenate.

17. It assumes file paths provided in the file component are valid relative or absolute paths.


## Extra Credit: Test Case Design

For extra credit, we have submitted a test suite in your_tests.flow that targets complex interactions and edge cases, not just basic functionality.

We believe the test_concat_stderr component is a particularly strong test case that many might overlook.

Component to check: test_concat_stderr

Why this is a good test case:

This test target is designed to run the shell equivalent of echo "---" ; mkdir a 2>&1 ) | wc. It stress-tests three different components in a single, complex graph:

Tests concatenate: It forces concatenate to run two very different kinds of components: a simple node (part_0) and an stderr component (part_1).

Tests stderr: It forces the stderr component to correctly capture the error output from a failing command (mkdir a).

Tests pipe: It forces the pipe to treat the combined output of concatenate (which includes both a normal stdout string and a captured stderr string) as a single, valid input for wc.

This test is powerful because it validates that all the I/O streams are being opened, closed, and passed correctly in sequence. A bug in waitpid (in execute_node) or file descriptor management (in execute_pipe or execute_stderr) would cause this test to fail, hang, or produce an incorrect count.

----------------------------------------------------------------**The End**----------------------------------------------------------------
