// MLFQ Test Program (Nahian's Part)
// This program tests the MLFQ queue system

#include "types.h"
#include "stat.h"
#include "user.h"

int
main(int argc, char *argv[])
{
  int pid;
  int i;
  
  printf(1, "\n=== MLFQ Queue Test Program ===\n");
  printf(1, "Testing queue architecture and movement logic\n\n");
  
  // Test 1: Fork multiple processes
  printf(1, "Test 1: Creating 3 child processes...\n");
  
  for(i = 0; i < 3; i++){
    pid = fork();
    if(pid == 0){
      // Child process - do some work
      printf(1, "Child %d (PID %d) started\n", i, getpid());
      
      // Simulate some CPU work
      int j, sum = 0;
      for(j = 0; j < 100000; j++){
        sum += j;
      }
      
      printf(1, "Child %d (PID %d) finished (sum=%d)\n", i, getpid(), sum);
      exit();
    }
  }
  
  // Parent waits for all children
  printf(1, "Parent waiting for children...\n");
  for(i = 0; i < 3; i++){
    wait();
  }
  
  printf(1, "\n=== MLFQ Test Complete ===\n");
  printf(1, "Check the console output above for MLFQ messages!\n");
  printf(1, "You should see:\n");
  printf(1, "  - 'MLFQ: Initialized 3 priority queues' at boot\n");
  printf(1, "  - Processes being added to queues\n\n");
  
  exit();
}
