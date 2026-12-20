--------------------------------------------------------------------------------------------------
--
-- NC4000 hardware stack
--
-- A 256 x 16-bit stack in synchronous RAM with an 8-bit stack pointer (SP).
-- Two of these are used, one for the data stack and one for the return stack
-- (see stack_engine.vhd).
--
-- SP points at the top of the stack, and data_out always shows the value stored
-- there, so a register popping the stack can take data_out on the same clock edge.
--
-- Operations (one at a time, on the rising edge of clock):
--
--   reset    SP = FF (empty). data_out is undefined until something is pushed.
--   push     SP = SP + 1, RAM[SP] = data_in. data_out shows data_in.
--   pop      SP = SP - 1. data_out shows RAM[SP].
--   load_sp  SP = sp_in. data_out shows RAM[SP].
--   (none)   SP and data_out are unchanged.
--
-- SP wraps round at 00 and FF. The RAM is not cleared by reset.
--
-- Control:
--
--   reset, push, pop and load_sp must never be asserted together. The decoder
--   guarantees this; this module does not check it.
--
-- Implementation:
--
--   One 8-bit adder gives the new SP and the RAM address. Its first input is
--   01 for push, FF (-1) for pop and 00 otherwise. Its second input is FF for
--   reset, sp_in for load_sp and SP otherwise.
--
--   The RAM has a registered (synchronous) read. After a push, data_out comes
--   from a bypass register holding the pushed value, so no read-back is needed.
--
--   This plain description of the RAM is inferred as block RAM by most synthesis
--   tools, without vendor-specific components. Check the synthesis report to
--   confirm it.
--
--------------------------------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity stack is
    port (
        clock    : in  std_logic;
        reset    : in  std_logic;

        -- Control
        push     : in  std_logic;
        pop      : in  std_logic;
        load_sp  : in  std_logic;

        -- Data
        sp_in    : in  std_logic_vector(7 downto 0);
        data_in  : in  std_logic_vector(15 downto 0);
        sp_out   : out std_logic_vector(7 downto 0);
        data_out : out std_logic_vector(15 downto 0)
    );
end entity;

architecture rtl of stack is

    type ram_type is array(0 to 255) of std_logic_vector(15 downto 0);
    signal ram : ram_type;

    signal sp        : std_logic_vector(7 downto 0);    -- stack pointer
    signal ram_out   : std_logic_vector(15 downto 0);   -- registered RAM read
    signal push_data : std_logic_vector(15 downto 0);   -- bypass: last value pushed
    signal push_reg  : std_logic;                       -- '1' after a push: use push_data

    signal add_a     : std_logic_vector(7 downto 0);
    signal add_b     : std_logic_vector(7 downto 0);
    signal adder     : std_logic_vector(7 downto 0);    -- new SP and RAM address
    signal en        : std_logic;                       -- any operation this cycle

begin

    ----------------------------------------------------------------------------------------------
    -- New stack pointer: add_a = 01 (push), FF (pop) or 00; add_b = FF (reset), sp_in or SP
    ----------------------------------------------------------------------------------------------

    add_a(7 downto 1) <= (others => pop);
    add_a(0)          <= push or pop;

    add_b <= (others => '1') when reset = '1'   else
             sp_in           when load_sp = '1' else
             sp;

    adder <= std_logic_vector(unsigned(add_a) + unsigned(add_b));

    en <= push or pop or load_sp or reset;

    ----------------------------------------------------------------------------------------------
    -- Outputs: the top of the stack comes from the bypass register after a push
    ----------------------------------------------------------------------------------------------

    sp_out   <= sp;
    data_out <= push_data when push_reg = '1' else ram_out;

    ----------------------------------------------------------------------------------------------
    -- Stack pointer
    ----------------------------------------------------------------------------------------------

    sp_register : process(clock)
    begin
        if rising_edge(clock) then
            if en = '1' then
                sp <= adder;
            end if;
        end if;
    end process;

    ----------------------------------------------------------------------------------------------
    -- Stack RAM: a push writes the new top; any other operation reads it
    ----------------------------------------------------------------------------------------------

    stack_memory : process(clock)
    begin
        if rising_edge(clock) then
            if push = '1' then
                ram(to_integer(unsigned(adder))) <= data_in;
            elsif en = '1' then
                ram_out <= ram(to_integer(unsigned(adder)));
            end if;
        end if;
    end process;

    ----------------------------------------------------------------------------------------------
    -- Push bypass: set by a push, cleared by any other operation, held when idle
    ----------------------------------------------------------------------------------------------

    top_of_stack : process(clock)
    begin
        if rising_edge(clock) then
            if en = '1' then
                push_reg <= push;
                if push = '1' then
                    push_data <= data_in;
                end if;
            end if;
        end if;
    end process;

end architecture;
