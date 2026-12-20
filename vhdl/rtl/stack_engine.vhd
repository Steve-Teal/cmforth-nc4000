--------------------------------------------------------------------------------------------------
--
-- NC4000 stack engine
--
-- The three on-chip registers T, N and I, and the two hardware stacks behind them.
-- Together they form the NC4000's 515-cell stack (Ting 3.4.6):
--
--   data stack (256) - N - T - I - return stack (256)
--
-- The data stack holds values pushed out of N; the return stack holds values pushed
-- out of I. Both are instances of stack.vhd, so the value on top of each stack is
-- always available to be popped on the next clock edge.
--
-- Data inputs:
--
--   shifter_in   32-bit result of the ALU and shifter: N in 31:16, T in 15:0
--   data_in      memory data bus, to N
--   pc_plus1_c   return address for a call: PC + 1, with the carry flag in bit 15
--
-- Data outputs:
--
--   t, n, i      the three registers
--   jk           both stack pointers, for reading register 0:
--                return stack pointer in 15:8, data stack pointer in 7:0 (FF = empty)
--   i_zero       '1' when I = 0 (for NEXT and TIMES)
--   ds_out       top of the data stack   (for simulation and debugging)
--   rs_out       top of the return stack (for simulation and debugging)
--
-- Control (each '1' for one clock cycle):
--
--   load_t        T = shifter_in(15:0)
--
--   n_from_t      N = T
--   n_from_data   N = data_in
--   n_from_shift  N = shifter_in(31:16)
--   n_from_stack  N = top of the data stack (with pop_ds)
--
--   i_from_t      I = T                  (with push_rs for >R and TIMES, alone for DFC1)
--   i_from_stack  I = top of the return stack (with pop_rs)
--   i_dec         I = I - 1
--   i_call        I = pc_plus1_c         (with push_rs)
--
--   push_ds       push N onto the data stack
--   pop_ds        pop the data stack
--   push_rs       push I onto the return stack
--   pop_rs        pop the return stack
--
--   load_jk       load both stack pointers from T (writing register 0):
--                 return stack pointer from 15:8, data stack pointer from 7:0
--
-- With no control asserted, every register and both stacks hold their values.
-- All transfers use the values from before the clock edge, so for example
-- "i_from_t push_rs" pushes the old I and loads I with the old T.
--
-- Rules the decoder must keep (this module does not check them):
--
--   at most one n_from_* and at most one i_from_* / i_dec / i_call at a time;
--   never push and pop the same stack together;
--   pop_ds only with n_from_stack, and pop_rs only with i_from_stack;
--   load_jk only on its own, with no stack operation.
--
-- reset clears T, N and I to 0 and empties both stacks.
--
--------------------------------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity stack_engine is
    port (
        clock        : in  std_logic;
        reset        : in  std_logic;

        -- Data inputs
        shifter_in   : in  std_logic_vector(31 downto 0);
        data_in      : in  std_logic_vector(15 downto 0);
        pc_plus1_c   : in  std_logic_vector(15 downto 0);

        -- Data outputs
        t            : out std_logic_vector(15 downto 0);
        n            : out std_logic_vector(15 downto 0);
        i            : out std_logic_vector(15 downto 0);
        jk           : out std_logic_vector(15 downto 0);
        i_zero       : out std_logic;

        -- Simulation and debugging
        ds_out       : out std_logic_vector(15 downto 0);
        rs_out       : out std_logic_vector(15 downto 0);

        -- Control: T
        load_t       : in  std_logic;

        -- Control: N
        n_from_t     : in  std_logic;
        n_from_data  : in  std_logic;
        n_from_shift : in  std_logic;
        n_from_stack : in  std_logic;

        -- Control: I
        i_from_t     : in  std_logic;
        i_from_stack : in  std_logic;
        i_dec        : in  std_logic;
        i_call       : in  std_logic;

        -- Control: stacks
        push_ds      : in  std_logic;
        pop_ds       : in  std_logic;
        push_rs      : in  std_logic;
        pop_rs       : in  std_logic;
        load_jk      : in  std_logic
    );
end entity;

architecture rtl of stack_engine is

    signal t_reg            : std_logic_vector(15 downto 0);
    signal n_reg            : std_logic_vector(15 downto 0);
    signal i_reg            : std_logic_vector(15 downto 0);

    signal data_stack_out   : std_logic_vector(15 downto 0);   -- top of the data stack
    signal return_stack_out : std_logic_vector(15 downto 0);   -- top of the return stack

    signal i_minus1         : std_logic_vector(16 downto 0);   -- I - 1, bit 16 set when I = 0

begin

    ----------------------------------------------------------------------------------------------
    -- The two hardware stacks: N is pushed onto the data stack, I onto the return stack
    ----------------------------------------------------------------------------------------------

    data_stack : entity work.stack
        port map (
            clock    => clock,
            reset    => reset,
            push     => push_ds,
            pop      => pop_ds,
            load_sp  => load_jk,
            sp_in    => t_reg(7 downto 0),
            data_in  => n_reg,
            sp_out   => jk(7 downto 0),
            data_out => data_stack_out
        );

    return_stack : entity work.stack
        port map (
            clock    => clock,
            reset    => reset,
            push     => push_rs,
            pop      => pop_rs,
            load_sp  => load_jk,
            sp_in    => t_reg(15 downto 8),
            data_in  => i_reg,
            sp_out   => jk(15 downto 8),
            data_out => return_stack_out
        );

    ----------------------------------------------------------------------------------------------
    -- Outputs
    ----------------------------------------------------------------------------------------------

    t      <= t_reg;
    n      <= n_reg;
    i      <= i_reg;

    ds_out <= data_stack_out;
    rs_out <= return_stack_out;

    ----------------------------------------------------------------------------------------------
    -- I - 1 and the zero flag from one subtractor
    --
    -- With a 0 placed in front of I, ('0' & I) - 1 only borrows into bit 16 when I = 0
    -- (00000 - 1 = 1FFFF), so bit 16 is the zero flag and bits 15:0 are I - 1.
    ----------------------------------------------------------------------------------------------

    i_minus1 <= std_logic_vector(unsigned('0' & i_reg) - 1);
    i_zero   <= i_minus1(16);

    ----------------------------------------------------------------------------------------------
    -- T register: loaded only from the shifter
    ----------------------------------------------------------------------------------------------

    t_register : process(clock)
    begin
        if rising_edge(clock) then
            if reset = '1' then
                t_reg <= (others => '0');
            elsif load_t = '1' then
                t_reg <= shifter_in(15 downto 0);
            end if;
        end if;
    end process;

    ----------------------------------------------------------------------------------------------
    -- N register: from the memory bus, the shifter, T or the data stack
    ----------------------------------------------------------------------------------------------

    n_register : process(clock)
    begin
        if rising_edge(clock) then
            if reset = '1' then
                n_reg <= (others => '0');
            elsif n_from_data = '1' then
                n_reg <= data_in;
            elsif n_from_shift = '1' then
                n_reg <= shifter_in(31 downto 16);
            elsif n_from_t = '1' then
                n_reg <= t_reg;
            elsif n_from_stack = '1' then
                n_reg <= data_stack_out;
            end if;
        end if;
    end process;

    ----------------------------------------------------------------------------------------------
    -- I register: from T, the return stack, I - 1 or the return address
    ----------------------------------------------------------------------------------------------

    i_register : process(clock)
    begin
        if rising_edge(clock) then
            if reset = '1' then
                i_reg <= (others => '0');
            elsif i_from_t = '1' then
                i_reg <= t_reg;
            elsif i_from_stack = '1' then
                i_reg <= return_stack_out;
            elsif i_dec = '1' then
                i_reg <= i_minus1(15 downto 0);
            elsif i_call = '1' then
                i_reg <= pc_plus1_c;
            end if;
        end if;
    end process;

end architecture;
