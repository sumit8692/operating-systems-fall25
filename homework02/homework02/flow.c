/*
 * flow.c
 *
 * This program interprets and executes a .flow file, which defines a
 * data-flow graph of processes. It sets up pipes and redirections
 * as specified in the graph and executes a final target component.
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>     // For fork, execvp, pipe, dup2, close
#include <sys/wait.h>   // For waitpid
#include <fcntl.h>      // For open, O_RDONLY, O_WRONLY, etc.
#include <errno.h>      // For perror

// --- Constants ---
#define MAX_COMPONENTS 100 // Max total components (nodes, pipes, etc.)
#define MAX_ARGS 10        // Max arguments for a command (used for "sh -c")
#define MAX_PARTS 10       // Max parts for a 'concatenate' component
#define MAX_NAME_LEN 100
#define MAX_CMD_LEN 256

// --- Data Structures ---

/**
 * @brief Defines the type of a component in the flow graph.
 */
typedef enum {
    TYPE_NONE,
    TYPE_NODE,
    TYPE_PIPE,
    TYPE_CONCATENATE,
    TYPE_STDERR,
    TYPE_FILE // Extra Credit
} ComponentType;

/**
 * @brief A unified struct to store any type of component.
 * The 'type' field determines which other fields are valid.
 */
typedef struct {
    char name[MAX_NAME_LEN];
    ComponentType type;

    // --- Data for each type ---
    
    // For TYPE_NODE
    char command[MAX_CMD_LEN]; // The raw command string (e.g., "ls -la")
    char *argv[MAX_ARGS];      // Parsed arguments for execvp (e.g., {"sh", "-c", "ls -la", NULL})

    // For TYPE_PIPE
    char from[MAX_NAME_LEN];
    char to[MAX_NAME_LEN];

    // For TYPE_CONCATENATE
    int num_parts;
    char parts[MAX_PARTS][MAX_NAME_LEN];

    // For TYPE_STDERR
    char from_node[MAX_NAME_LEN]; // The node whose stderr to capture

    // For TYPE_FILE
    char filename[MAX_CMD_LEN]; // The path to the file

} Component;

// --- Global State ---

/**
 * @brief The main graph, stored as an array of all components.
 */
Component g_graph[MAX_COMPONENTS];
int g_component_count = 0;

/**
 * @brief Used for cycle detection during execution.
 * 0 = unvisited, 1 = currently visiting 
 */
int g_visiting[MAX_COMPONENTS] = {0};

// --- Forward Declarations ---

void execute_target(const char *name, int stdin_fd, int stdout_fd, int stderr_fd);
Component *find_component(const char *name);
int get_component_index(const char *name);

// --- Error Handling ---

/**
 * @brief Prints a formatted error and exits.
 * @param msg The error message.
 */
void fail_exit(const char *msg) {
    fprintf(stderr, "Error: %s\n", msg);
    exit(EXIT_FAILURE);
}

/**
 * @brief Prints a formatted error for a specific component and exits.
 * @param comp_name The name of the component causing the error.
 * @param msg The error message.
 */
void fail_component_exit(const char *comp_name, const char *msg) {
    fprintf(stderr, "Error in component '%s': %s\n", comp_name, msg);
    exit(EXIT_FAILURE);
}

// --- Parsing ---

/**
 * @brief Parses a node's command string into an argv array
 * for use with `sh -c`. This correctly handles quoted arguments.
 * @param node The node component to process.
 */
void parse_command_for_shell(Component *node) {
    // We will use "sh -c" to execute the command string.
    // This makes the shell handle parsing of quotes and arguments.
    // `node->command` is already allocated as part of the struct.
    // We just need to set up the pointers in `argv`.
    node->argv[0] = "/bin/sh";
    node->argv[1] = "-c";
    node->argv[2] = node->command; // Point to the command string
    node->argv[3] = NULL;
}

/**
 * @brief Reads and parses the .flow file, populating the global g_graph.
 * @param filename The name of the .flow file to parse.
 */
void parse_file(const char *filename) {
    FILE *fp = fopen(filename, "r");
    if (!fp) {
        perror("fopen");
        fail_exit("Could not open flow file.");
    }

    char *line = NULL;
    size_t len = 0;
    Component *current_comp = NULL;

    while (getline(&line, &len, fp) != -1) {
        // Trim newline
        line[strcspn(line, "\n")] = 0;

        // Skip empty lines
        if (strlen(line) == 0) {
            current_comp = NULL; // End of a component block
            continue;
        }

        // Parse "key=value"
        char key[MAX_NAME_LEN], value[MAX_CMD_LEN];
        if (sscanf(line, " %[^=]=%[^\n]", key, value) != 2) {
            continue; // Ignore malformed lines (per spec)
        }

        // --- Check for new component definitions ---
        if (strcmp(key, "node") == 0) {
            current_comp = &g_graph[g_component_count++];
            current_comp->type = TYPE_NODE;
            strcpy(current_comp->name, value);
        } else if (strcmp(key, "pipe") == 0) {
            current_comp = &g_graph[g_component_count++];
            current_comp->type = TYPE_PIPE;
            strcpy(current_comp->name, value);
        } else if (strcmp(key, "concatenate") == 0) {
            current_comp = &g_graph[g_component_count++];
            current_comp->type = TYPE_CONCATENATE;
            strcpy(current_comp->name, value);
        } else if (strcmp(key, "stderr") == 0) {
            current_comp = &g_graph[g_component_count++];
            current_comp->type = TYPE_STDERR;
            strcpy(current_comp->name, value);
        } else if (strcmp(key, "file") == 0) {
            current_comp = &g_graph[g_component_count++];
            current_comp->type = TYPE_FILE;
            strcpy(current_comp->name, value);
        }
        // --- attributes of the current component ---
        else if (current_comp) {
            if (strcmp(key, "command") == 0) {
                strcpy(current_comp->command, value);
                parse_command_for_shell(current_comp);
            } else if (strcmp(key, "from") == 0) {
                if (current_comp->type == TYPE_PIPE) {
                    strcpy(current_comp->from, value);
                } else if (current_comp->type == TYPE_STDERR) {
                    strcpy(current_comp->from_node, value);
                }
            } else if (strcmp(key, "to") == 0) {
                strcpy(current_comp->to, value);
            } else if (strcmp(key, "parts") == 0) {
                current_comp->num_parts = atoi(value);
            } else if (strncmp(key, "part_", 5) == 0) {
                int part_index = atoi(key + 5);
                if (part_index >= 0 && part_index < MAX_PARTS) {
                    strcpy(current_comp->parts[part_index], value);
                }
            } else if (strcmp(key, "name") == 0) { // For 'file'
                strcpy(current_comp->filename, value);
            }
        }
    }
    free(line);
    fclose(fp);
}

// --- Component Finders ---

/**
 * @brief Finds a component in the global graph by its name.
 * @param name The name of the component to find.
 * @return A pointer to the Component, or NULL if not found.
 */
Component *find_component(const char *name) {
    for (int i = 0; i < g_component_count; i++) {
        if (strcmp(g_graph[i].name, name) == 0) {
            return &g_graph[i];
        }
    }
    return NULL;
}

/**
 * @brief Gets the index of a component in the global graph by its name.
 * @param name The name of the component.
 * @return The index, or -1 if not found.
 */
int get_component_index(const char *name) {
    for (int i = 0; i < g_component_count; i++) {
        if (strcmp(g_graph[i].name, name) == 0) {
            return i;
        }
    }
    return -1;
}

// --- Execution Logic ---

/**
 * @brief Executes a TYPE_NODE component.
 * This forks, redirects I/O, and execs the command.
 * The parent process waits for the child to complete.
 */
void execute_node(Component *comp, int stdin_fd, int stdout_fd, int stderr_fd) {
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        fail_exit("Fork failed during node execution.");
    }

    if (pid == 0) { // --- Child Process ---
        // Redirect stdin if not default
        if (stdin_fd != STDIN_FILENO) {
            if (dup2(stdin_fd, STDIN_FILENO) < 0)
                perror("dup2 stdin");
            close(stdin_fd);
        }
        // Redirect stdout if not default
        if (stdout_fd != STDOUT_FILENO) {
            if (dup2(stdout_fd, STDOUT_FILENO) < 0)
                perror("dup2 stdout");
            close(stdout_fd);
        }
        // Redirect stderr if not default
        if (stderr_fd != STDERR_FILENO) {
            if (dup2(stderr_fd, STDERR_FILENO) < 0)
                perror("dup2 stderr");
            close(stderr_fd);
        }

        // Execute the command
        execvp(comp->argv[0], comp->argv);
        
        // execvp only returns on error
        perror("execvp");
        exit(EXIT_FAILURE); // Child exits on exec error

    } else { // --- Parent Process ---
        // Parent waits for the child node to finish
        waitpid(pid, NULL, 0);
    }
}

/**
 * @brief Executes a TYPE_STDERR component.
 * It runs the 'from' node, but redirects the node's *stderr*
 * to this component's *stdout*. The node's original *stdout*
 * is redirected to /dev/null.
 */
void execute_stderr(Component *comp, int stdin_fd, int stdout_fd, int stderr_fd) {
    // Open /dev/null to discard the node's original stdout
    int dev_null_fd = open("/dev/null", O_WRONLY);
    if (dev_null_fd < 0) {
        perror("open /dev/null");
        fail_exit("Could not open /dev/null.");
    }

    // Execute the 'from' node:
    // - Its stdin is our stdin
    // - Its stdout goes to /dev/null
    // - Its stderr goes to our stdout
    execute_target(comp->from_node, stdin_fd, dev_null_fd, stdout_fd);

    close(dev_null_fd);
}

/**
 * @brief Executes a TYPE_CONCATENATE component.
 * It runs each 'part' sequentially, one after the other.
 * All parts use the same stdin, stdout, and stderr.
 */
void execute_concatenate(Component *comp, int stdin_fd, int stdout_fd, int stderr_fd) {
    for (int i = 0; i < comp->num_parts; i++) {
        // Execute each part. Because execute_target for a node waits,
        // this will run them in sequential order.
        execute_target(comp->parts[i], stdin_fd, stdout_fd, stderr_fd);
    }
}

/**
 * @brief Executes a TYPE_PIPE component.
 * This is the most complex. It handles 4 cases:
 * 1. file -> node/pipe/...
 * 2. node/pipe/... -> file
 * 3. file -> file (copies)
 * 4. node/pipe/... -> node/pipe/... (standard pipe)
 */
void execute_pipe(Component *comp, int stdin_fd, int stdout_fd, int stderr_fd) {
    Component *from_comp = find_component(comp->from);
    Component *to_comp = find_component(comp->to);

    if (!from_comp) fail_component_exit(comp->name, " 'from' component not found.");
    if (!to_comp) fail_component_exit(comp->name, " 'to' component not found.");

    // --- Case 1 & 2: 'file' as source or destination ---
    if (from_comp->type == TYPE_FILE) {
        int file_in_fd = open(from_comp->filename, O_RDONLY);
        if (file_in_fd < 0) {
            perror(from_comp->filename);
            fail_component_exit(from_comp->name, "File not found or cannot be read.");
        }
        
        // Recursively execute the 'to' component, with its stdin
        // coming from the opened file.
        execute_target(comp->to, file_in_fd, stdout_fd, stderr_fd);
        
        close(file_in_fd);
        return; // This pipe's job is done.
    }

    if (to_comp->type == TYPE_FILE) {
        int file_out_fd = open(to_comp->filename, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (file_out_fd < 0) {
            perror(to_comp->filename);
            fail_component_exit(to_comp->name, "Cannot write to file.");
        }

        // Recursively execute the 'from' component, with its stdout
        // going to the opened file.
        execute_target(comp->from, stdin_fd, file_out_fd, stderr_fd);
        
        close(file_out_fd);
        return; // This pipe's job is done.
    }

    // --- Case 4: Standard Process-to-Process Pipe ---
    int pfd[2];
    if (pipe(pfd) < 0) {
        perror("pipe");
        fail_exit("Pipe creation failed.");
    }
    
    // We need two parallel processes: one for the 'from' part
    // and one for the 'to' part.
    
    pid_t from_pid = fork();
    if (from_pid < 0) fail_exit("Fork failed for 'from' side of pipe.");

    if (from_pid == 0) { // 'from' Child Process
        close(pfd[0]); // Don't need read end
        
        // Execute the 'from' component
        // - Its stdin is our inherited stdin
        // - Its stdout is the pipe's write end
        // - Its stderr is our inherited stderr
        execute_target(comp->from, stdin_fd, pfd[1], stderr_fd);
        
        close(pfd[1]); // Done writing
        exit(EXIT_SUCCESS); // 'from' side child exits
    }

    pid_t to_pid = fork();
    if (to_pid < 0) fail_exit("Fork failed for 'to' side of pipe.");

    if (to_pid == 0) { // 'to' Child Process
        close(pfd[1]); // Don't need write end
        
        // Execute the 'to' component
        // - Its stdin is the pipe's read end
        // - Its stdout is our inherited stdout
        // - Its stderr is our inherited stderr
        execute_target(comp->to, pfd[0], stdout_fd, stderr_fd);
        
        close(pfd[0]); // Done reading
        exit(EXIT_SUCCESS); // 'to' side child exits
    }

    // --- Parent Process (for the pipe) ---
    // Close *both* ends of the pipe in the parent.
    // This is crucial. If we don't, the children might hang.
    close(pfd[0]);
    close(pfd[1]);

    // Wait for both children to complete
    waitpid(from_pid, NULL, 0);
    waitpid(to_pid, NULL, 0);
}

/**
 * @brief The main recursive execution dispatcher.
 * It finds the component by name, checks for cycles, and
 * calls the appropriate helper function (execute_node, etc.).
 *
 * @param name The name of the component to execute.
 * @param stdin_fd The file descriptor to use for this component's stdin.
 * @param stdout_fd The file descriptor to use for this component's stdout.
 * @param stderr_fd The file descriptor to use for this component's stderr.
 */
void execute_target(const char *name, int stdin_fd, int stdout_fd, int stderr_fd) {
    int index = get_component_index(name);
    if (index < 0) {
        fprintf(stderr, "Error: Component '%s' not found.\n", name);
        exit(EXIT_FAILURE);
    }

    // --- Cycle Detection ---
    if (g_visiting[index] == 1) {
        fprintf(stderr, "Error: Circular dependency detected involving '%s'.\n", name);
        exit(EXIT_FAILURE);
    }
    g_visiting[index] = 1; // Mark as "currently visiting"

    Component *comp = &g_graph[index];

    // --- Dispatch to the correct handler ---
    switch (comp->type) {
        case TYPE_NODE:
            execute_node(comp, stdin_fd, stdout_fd, stderr_fd);
            break;
        case TYPE_PIPE:
            execute_pipe(comp, stdin_fd, stdout_fd, stderr_fd);
            break;
        case TYPE_CONCATENATE:
            execute_concatenate(comp, stdin_fd, stdout_fd, stderr_fd);
            break;
        case TYPE_STDERR:
            execute_stderr(comp, stdin_fd, stdout_fd, stderr_fd);
            break;
        case TYPE_FILE:
            // A 'file' component cannot be an executable target.
            // It can only be a 'from' or 'to' in a pipe.
            fail_component_exit(name, "'file' component cannot be a final target.");
            break;
        case TYPE_NONE:
        default:
            fail_component_exit(name, "Unknown component type.");
    }

    g_visiting[index] = 0; // Mark as "done visiting" for this path
}

// --- Main Function ---

int main(int argc, char *argv[]) {
    // --- Argument Validation ---
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <flow_file> <target_action>\n", argv[0]);
        return EXIT_FAILURE;
    }

    const char *filename = argv[1];
    const char *target_name = argv[2];

    // --- 1. Parse the file ---
    parse_file(filename);

    // --- 2. Check if the final target exists ---
    if (find_component(target_name) == NULL) {
        fprintf(stderr, "Error: Final target '%s' not found in %s.\n", target_name, filename);
        return EXIT_FAILURE;
    }

    // --- 3. Execute the graph ---
    // The final target runs with the process's standard I/O.
    execute_target(target_name, STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO);

    return EXIT_SUCCESS;
}
