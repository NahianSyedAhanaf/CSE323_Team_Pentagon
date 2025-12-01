#include "types.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "mmu.h"
#include "x86.h"
#include "proc.h"
#include "spinlock.h"

struct {
  struct spinlock lock;
  struct proc proc[NPROC];
} ptable;

static struct proc *initproc;

int nextpid = 1;
extern void forkret(void);
extern void trapret(void);

// ============== MLFQ QUEUE SYSTEM (Nahian's Part) ==============

// Queue structure: array of process pointers for each priority level
struct {
  struct proc *procs[NPROC];   // Array of process pointers in this queue
  int size;                     // Number of processes in queue
} mlfq[NQUEUE];

// Global tick counter for priority boosting
int global_ticks = 0;

static void wakeup1(void *chan);

void
pinit(void)
{
  initlock(&ptable.lock, "ptable");
  
  // Initialize MLFQ queues (Nahian's Part)
  mlfq_init();
}

// ============== MLFQ FUNCTIONS (Nahian's Part) ==============

// Initialize all MLFQ queues
void
mlfq_init(void)
{
  int i, j;
  for(i = 0; i < NQUEUE; i++){
    mlfq[i].size = 0;
    for(j = 0; j < NPROC; j++){
      mlfq[i].procs[j] = 0;
    }
  }
  global_ticks = 0;
  cprintf("MLFQ: Initialized %d priority queues\n", NQUEUE);
}

// Add a process to a specific queue (at the end - FIFO order)
void
enqueue(struct proc *p, int queue_level)
{
  if(queue_level < 0 || queue_level >= NQUEUE){
    cprintf("MLFQ ERROR: Invalid queue level %d\n", queue_level);
    return;
  }
  
  if(mlfq[queue_level].size >= NPROC){
    cprintf("MLFQ ERROR: Queue %d is full!\n", queue_level);
    return;
  }
  
  // Check if process is already in this queue
  int i;
  for(i = 0; i < mlfq[queue_level].size; i++){
    if(mlfq[queue_level].procs[i] == p){
      return;  // Already in queue, don't add again
    }
  }
  
  // Add to end of queue
  mlfq[queue_level].procs[mlfq[queue_level].size] = p;
  mlfq[queue_level].size++;
  p->queue_level = queue_level;
  p->ticks_used = 0;  // Reset ticks when entering new queue
}

// Remove and return the first RUNNABLE process from a queue (FIFO)
struct proc*
dequeue(int queue_level)
{
  if(queue_level < 0 || queue_level >= NQUEUE){
    return 0;
  }
  
  if(mlfq[queue_level].size == 0){
    return 0;  // Queue is empty
  }
  
  // Find first RUNNABLE process in queue
  int i, j;
  for(i = 0; i < mlfq[queue_level].size; i++){
    struct proc *p = mlfq[queue_level].procs[i];
    if(p && p->state == RUNNABLE){
      // Remove this process by shifting remaining elements
      for(j = i; j < mlfq[queue_level].size - 1; j++){
        mlfq[queue_level].procs[j] = mlfq[queue_level].procs[j + 1];
      }
      mlfq[queue_level].procs[mlfq[queue_level].size - 1] = 0;
      mlfq[queue_level].size--;
      return p;
    }
  }
  
  return 0;  // No RUNNABLE process found
}

// Remove a specific process from its current queue
void
remove_from_queue(struct proc *p)
{
  if(p == 0) return;
  
  int queue_level = p->queue_level;
  if(queue_level < 0 || queue_level >= NQUEUE){
    return;
  }
  
  int i, j;
  for(i = 0; i < mlfq[queue_level].size; i++){
    if(mlfq[queue_level].procs[i] == p){
      // Found it - shift remaining elements
      for(j = i; j < mlfq[queue_level].size - 1; j++){
        mlfq[queue_level].procs[j] = mlfq[queue_level].procs[j + 1];
      }
      mlfq[queue_level].procs[mlfq[queue_level].size - 1] = 0;
      mlfq[queue_level].size--;
      return;
    }
  }
}

// Move a process to a different queue
void
move_to_queue(struct proc *p, int new_queue)
{
  if(p == 0) return;
  if(new_queue < 0 || new_queue >= NQUEUE) return;
  
  // Remove from current queue
  remove_from_queue(p);
  
  // Add to new queue
  enqueue(p, new_queue);
  
  // Debug output
  cprintf("MLFQ: Process %d (%s) moved to Q%d\n", p->pid, p->name, new_queue);
}

// Demote a process to lower priority queue (called when quantum expires)
void
demote_process(struct proc *p)
{
  if(p == 0) return;
  
  int current = p->queue_level;
  if(current < QUEUE_LOW){  // Can still demote
    move_to_queue(p, current + 1);
    cprintf("MLFQ: Process %d DEMOTED to Q%d (used too much CPU)\n", 
            p->pid, current + 1);
  } else {
    // Already at lowest queue, just re-add to end
    remove_from_queue(p);
    enqueue(p, QUEUE_LOW);
  }
}

// Promote a process to higher priority queue (called after I/O wait)
void
promote_process(struct proc *p)
{
  if(p == 0) return;
  
  int current = p->queue_level;
  if(current > QUEUE_HIGH){  // Can still promote
    move_to_queue(p, current - 1);
    cprintf("MLFQ: Process %d PROMOTED to Q%d (I/O behavior)\n", 
            p->pid, current - 1);
  }
}

// Priority boost: Move ALL processes to highest priority queue
// This prevents starvation of low-priority processes
void
priority_boost(void)
{
  struct proc *p;
  int i;
  
  cprintf("MLFQ: === PRIORITY BOOST === (tick %d)\n", global_ticks);
  
  // Clear all queues first
  for(i = 0; i < NQUEUE; i++){
    mlfq[i].size = 0;
  }
  
  // Move all RUNNABLE processes to Q0
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->state == RUNNABLE || p->state == RUNNING){
      p->queue_level = QUEUE_HIGH;
      p->ticks_used = 0;
      enqueue(p, QUEUE_HIGH);
    }
  }
  
  cprintf("MLFQ: All processes boosted to Q0\n");
}

// Get the time quantum for a given queue level
int
get_quantum(int queue_level)
{
  switch(queue_level){
    case QUEUE_HIGH: return QUANTUM_Q0;
    case QUEUE_MID:  return QUANTUM_Q1;
    case QUEUE_LOW:  return QUANTUM_Q2;
    default:         return QUANTUM_Q0;
  }
}

// Debug function: Print all queues and their processes
void
print_queues(void)
{
  int i, j;
  
  cprintf("\n========== MLFQ Queue Status ==========\n");
  for(i = 0; i < NQUEUE; i++){
    cprintf("Q%d (quantum=%d ticks): [", i, get_quantum(i));
    for(j = 0; j < mlfq[i].size; j++){
      struct proc *p = mlfq[i].procs[j];
      if(p){
        cprintf(" %d:%s", p->pid, p->name);
      }
    }
    cprintf(" ] (size=%d)\n", mlfq[i].size);
  }
  cprintf("Global ticks: %d\n", global_ticks);
  cprintf("========================================\n\n");
}

// Must be called with interrupts disabled
int
cpuid() {
  return mycpu()-cpus;
}

// Must be called with interrupts disabled to avoid the caller being
// rescheduled between reading lapicid and running through the loop.
struct cpu*
mycpu(void)
{
  int apicid, i;
  
  if(readeflags()&FL_IF)
    panic("mycpu called with interrupts enabled\n");
  
  apicid = lapicid();
  // APIC IDs are not guaranteed to be contiguous. Maybe we should have
  // a reverse map, or reserve a register to store &cpus[i].
  for (i = 0; i < ncpu; ++i) {
    if (cpus[i].apicid == apicid)
      return &cpus[i];
  }
  panic("unknown apicid\n");
}

// Disable interrupts so that we are not rescheduled
// while reading proc from the cpu structure
struct proc*
myproc(void) {
  struct cpu *c;
  struct proc *p;
  pushcli();
  c = mycpu();
  p = c->proc;
  popcli();
  return p;
}

//PAGEBREAK: 32
// Look in the process table for an UNUSED proc.
// If found, change state to EMBRYO and initialize
// state required to run in the kernel.
// Otherwise return 0.
static struct proc*
allocproc(void)
{
  struct proc *p;
  char *sp;

  acquire(&ptable.lock);

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == UNUSED)
      goto found;

  release(&ptable.lock);
  return 0;

found:
  p->state = EMBRYO;
  p->pid = nextpid++;
  
  // Initialize MLFQ fields (Nahian's Part)
  p->queue_level = QUEUE_HIGH;  // New processes start at highest priority
  p->ticks_used = 0;
  p->total_ticks = 0;

  release(&ptable.lock);

  // Allocate kernel stack.
  if((p->kstack = kalloc()) == 0){
    p->state = UNUSED;
    return 0;
  }
  sp = p->kstack + KSTACKSIZE;

  // Leave room for trap frame.
  sp -= sizeof *p->tf;
  p->tf = (struct trapframe*)sp;

  // Set up new context to start executing at forkret,
  // which returns to trapret.
  sp -= 4;
  *(uint*)sp = (uint)trapret;

  sp -= sizeof *p->context;
  p->context = (struct context*)sp;
  memset(p->context, 0, sizeof *p->context);
  p->context->eip = (uint)forkret;

  return p;
}

//PAGEBREAK: 32
// Set up first user process.
void
userinit(void)
{
  struct proc *p;
  extern char _binary_initcode_start[], _binary_initcode_size[];

  p = allocproc();
  
  initproc = p;
  if((p->pgdir = setupkvm()) == 0)
    panic("userinit: out of memory?");
  inituvm(p->pgdir, _binary_initcode_start, (int)_binary_initcode_size);
  p->sz = PGSIZE;
  memset(p->tf, 0, sizeof(*p->tf));
  p->tf->cs = (SEG_UCODE << 3) | DPL_USER;
  p->tf->ds = (SEG_UDATA << 3) | DPL_USER;
  p->tf->es = p->tf->ds;
  p->tf->ss = p->tf->ds;
  p->tf->eflags = FL_IF;
  p->tf->esp = PGSIZE;
  p->tf->eip = 0;  // beginning of initcode.S

  safestrcpy(p->name, "initcode", sizeof(p->name));
  p->cwd = namei("/");

  // this assignment to p->state lets other cores
  // run this process. the acquire forces the above
  // writes to be visible, and the lock is also needed
  // because the assignment might not be atomic.
  acquire(&ptable.lock);

  p->state = RUNNABLE;
  
  // Add to MLFQ (Nahian's Part)
  enqueue(p, QUEUE_HIGH);

  release(&ptable.lock);
}

// Grow current process's memory by n bytes.
// Return 0 on success, -1 on failure.
int
growproc(int n)
{
  uint sz;
  struct proc *curproc = myproc();

  sz = curproc->sz;
  if(n > 0){
    if((sz = allocuvm(curproc->pgdir, sz, sz + n)) == 0)
      return -1;
  } else if(n < 0){
    if((sz = deallocuvm(curproc->pgdir, sz, sz + n)) == 0)
      return -1;
  }
  curproc->sz = sz;
  switchuvm(curproc);
  return 0;
}

// Create a new process copying p as the parent.
// Sets up stack to return as if from system call.
// Caller must set state of returned proc to RUNNABLE.
int
fork(void)
{
  int i, pid;
  struct proc *np;
  struct proc *curproc = myproc();

  // Allocate process.
  if((np = allocproc()) == 0){
    return -1;
  }

  // Copy process state from proc.
  if((np->pgdir = copyuvm(curproc->pgdir, curproc->sz)) == 0){
    kfree(np->kstack);
    np->kstack = 0;
    np->state = UNUSED;
    return -1;
  }
  np->sz = curproc->sz;
  np->parent = curproc;
  *np->tf = *curproc->tf;

  // Clear %eax so that fork returns 0 in the child.
  np->tf->eax = 0;

  for(i = 0; i < NOFILE; i++)
    if(curproc->ofile[i])
      np->ofile[i] = filedup(curproc->ofile[i]);
  np->cwd = idup(curproc->cwd);

  safestrcpy(np->name, curproc->name, sizeof(curproc->name));

  pid = np->pid;

  acquire(&ptable.lock);

  np->state = RUNNABLE;

  release(&ptable.lock);

  return pid;
}

// Exit the current process.  Does not return.
// An exited process remains in the zombie state
// until its parent calls wait() to find out it exited.
void
exit(void)
{
  struct proc *curproc = myproc();
  struct proc *p;
  int fd;

  if(curproc == initproc)
    panic("init exiting");

  // Close all open files.
  for(fd = 0; fd < NOFILE; fd++){
    if(curproc->ofile[fd]){
      fileclose(curproc->ofile[fd]);
      curproc->ofile[fd] = 0;
    }
  }

  begin_op();
  iput(curproc->cwd);
  end_op();
  curproc->cwd = 0;

  acquire(&ptable.lock);

  // Parent might be sleeping in wait().
  wakeup1(curproc->parent);

  // Pass abandoned children to init.
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->parent == curproc){
      p->parent = initproc;
      if(p->state == ZOMBIE)
        wakeup1(initproc);
    }
  }

  // Jump into the scheduler, never to return.
  curproc->state = ZOMBIE;
  sched();
  panic("zombie exit");
}

// Wait for a child process to exit and return its pid.
// Return -1 if this process has no children.
int
wait(void)
{
  struct proc *p;
  int havekids, pid;
  struct proc *curproc = myproc();
  
  acquire(&ptable.lock);
  for(;;){
    // Scan through table looking for exited children.
    havekids = 0;
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->parent != curproc)
        continue;
      havekids = 1;
      if(p->state == ZOMBIE){
        // Found one.
        pid = p->pid;
        kfree(p->kstack);
        p->kstack = 0;
        freevm(p->pgdir);
        p->pid = 0;
        p->parent = 0;
        p->name[0] = 0;
        p->killed = 0;
        p->state = UNUSED;
        release(&ptable.lock);
        return pid;
      }
    }

    // No point waiting if we don't have any children.
    if(!havekids || curproc->killed){
      release(&ptable.lock);
      return -1;
    }

    // Wait for children to exit.  (See wakeup1 call in proc_exit.)
    sleep(curproc, &ptable.lock);  //DOC: wait-sleep
  }
}

//PAGEBREAK: 42
// Per-CPU process scheduler.
// Each CPU calls scheduler() after setting itself up.
// Scheduler never returns.  It loops, doing:
//  - choose a process to run
//  - swtch to start running that process
//  - eventually that process transfers control
//      via swtch back to the scheduler.
void
scheduler(void)
{
  struct proc *p;
  struct cpu *c = mycpu();
  c->proc = 0;
  
  for(;;){
    // Enable interrupts on this processor.
    sti();

    // Loop over process table looking for process to run.
    acquire(&ptable.lock);
    for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
      if(p->state != RUNNABLE)
        continue;

      // Switch to chosen process.  It is the process's job
      // to release ptable.lock and then reacquire it
      // before jumping back to us.
      c->proc = p;
      switchuvm(p);
      p->state = RUNNING;

      swtch(&(c->scheduler), p->context);
      switchkvm();

      // Process is done running for now.
      // It should have changed its p->state before coming back.
      c->proc = 0;
    }
    release(&ptable.lock);

  }
}

// Enter scheduler.  Must hold only ptable.lock
// and have changed proc->state. Saves and restores
// intena because intena is a property of this
// kernel thread, not this CPU. It should
// be proc->intena and proc->ncli, but that would
// break in the few places where a lock is held but
// there's no process.
void
sched(void)
{
  int intena;
  struct proc *p = myproc();

  if(!holding(&ptable.lock))
    panic("sched ptable.lock");
  if(mycpu()->ncli != 1)
    panic("sched locks");
  if(p->state == RUNNING)
    panic("sched running");
  if(readeflags()&FL_IF)
    panic("sched interruptible");
  intena = mycpu()->intena;
  swtch(&p->context, mycpu()->scheduler);
  mycpu()->intena = intena;
}

// Give up the CPU for one scheduling round.
void
yield(void)
{
  acquire(&ptable.lock);  //DOC: yieldlock
  myproc()->state = RUNNABLE;
  sched();
  release(&ptable.lock);
}

// A fork child's very first scheduling by scheduler()
// will swtch here.  "Return" to user space.
void
forkret(void)
{
  static int first = 1;
  // Still holding ptable.lock from scheduler.
  release(&ptable.lock);

  if (first) {
    // Some initialization functions must be run in the context
    // of a regular process (e.g., they call sleep), and thus cannot
    // be run from main().
    first = 0;
    iinit(ROOTDEV);
    initlog(ROOTDEV);
  }

  // Return to "caller", actually trapret (see allocproc).
}

// Atomically release lock and sleep on chan.
// Reacquires lock when awakened.
void
sleep(void *chan, struct spinlock *lk)
{
  struct proc *p = myproc();
  
  if(p == 0)
    panic("sleep");

  if(lk == 0)
    panic("sleep without lk");

  // Must acquire ptable.lock in order to
  // change p->state and then call sched.
  // Once we hold ptable.lock, we can be
  // guaranteed that we won't miss any wakeup
  // (wakeup runs with ptable.lock locked),
  // so it's okay to release lk.
  if(lk != &ptable.lock){  //DOC: sleeplock0
    acquire(&ptable.lock);  //DOC: sleeplock1
    release(lk);
  }
  // Go to sleep.
  p->chan = chan;
  p->state = SLEEPING;

  sched();

  // Tidy up.
  p->chan = 0;

  // Reacquire original lock.
  if(lk != &ptable.lock){  //DOC: sleeplock2
    release(&ptable.lock);
    acquire(lk);
  }
}

//PAGEBREAK!
// Wake up all processes sleeping on chan.
// The ptable lock must be held.
static void
wakeup1(void *chan)
{
  struct proc *p;

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++)
    if(p->state == SLEEPING && p->chan == chan)
      p->state = RUNNABLE;
}

// Wake up all processes sleeping on chan.
void
wakeup(void *chan)
{
  acquire(&ptable.lock);
  wakeup1(chan);
  release(&ptable.lock);
}

// Kill the process with the given pid.
// Process won't exit until it returns
// to user space (see trap in trap.c).
int
kill(int pid)
{
  struct proc *p;

  acquire(&ptable.lock);
  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->pid == pid){
      p->killed = 1;
      // Wake process from sleep if necessary.
      if(p->state == SLEEPING)
        p->state = RUNNABLE;
      release(&ptable.lock);
      return 0;
    }
  }
  release(&ptable.lock);
  return -1;
}

//PAGEBREAK: 36
// Print a process listing to console.  For debugging.
// Runs when user types ^P on console.
// No lock to avoid wedging a stuck machine further.
void
procdump(void)
{
  static char *states[] = {
  [UNUSED]    "unused",
  [EMBRYO]    "embryo",
  [SLEEPING]  "sleep ",
  [RUNNABLE]  "runble",
  [RUNNING]   "run   ",
  [ZOMBIE]    "zombie"
  };
  int i;
  struct proc *p;
  char *state;
  uint pc[10];

  for(p = ptable.proc; p < &ptable.proc[NPROC]; p++){
    if(p->state == UNUSED)
      continue;
    if(p->state >= 0 && p->state < NELEM(states) && states[p->state])
      state = states[p->state];
    else
      state = "???";
    cprintf("%d %s %s", p->pid, state, p->name);
    if(p->state == SLEEPING){
      getcallerpcs((uint*)p->context->ebp+2, pc);
      for(i=0; i<10 && pc[i] != 0; i++)
        cprintf(" %p", pc[i]);
    }
    cprintf("\n");
  }
}
