--------------------------------------------------------------------------------------------------
--
-- NC4000 Hardware Stack
--
-- Implements a 256-word x 16-bit hardware stack using synchronous RAM and an 8-bit stack pointer.
--
-- The stack pointer (SP) addresses the current top-of-stack location in RAM.
-- All operations are synchronous and take effect on the rising edge of clock.
--
-- Operations:
--
--   reset   : Set SP to 0xFF and read RAM at address 0xFF.
--             The top-of-stack value is invalid following reset.
--
--   load_sp : Load SP from sp_in and read the corresponding RAM location.
--             data_out becomes the value stored at the new stack pointer.
--
--   push    : Increment SP and write data_in to the new stack location.
--             data_out becomes data_in.
--
--   pop     : Decrement SP and read RAM at the new stack location.
--             data_out becomes the value stored at the new stack pointer.
--
--   idle    : Retain SP and data_out.
--
-- Implementation:
--
--   A single 8-bit adder calculates the next stack pointer and RAM address.
--   The first operand is selected to give:
--
--       push : 0x01  (+1)
--       pop  : 0xFF  (-1, using two's complement)
--       idle : 0x00
--
--   The second operand is selected from the current SP, sp_in or 0xFF.
--   The 8-bit arithmetic wraps naturally at 0x00 and 0xFF.
--
--   RAM has a synchronous read output. Following a push, the newly written
--   value is supplied directly from push_data rather than reading it back
--   from RAM. This bypass allows data_out to reflect the pushed value
--   immediately after the active clock edge.
--
-- Control:
--
--   reset, load_sp, push and pop must be mutually exclusive.
--   This is enforced by the upstream control logic, not by this module.
--
--   RAM contents are not initialised or cleared by reset.
--   data_out is therefore undefined until a valid stack value is available.
--
-- RAM Inference:
--
-- In my experience with several FPGA synthesis tools, RAM described in
-- this generic VHDL form is normally inferred as dedicated block RAM,
-- without requiring vendor-specific components or attributes.
--
-- However, RAM inference is tool- and device-dependent. Some synthesis
-- tools may require a vendor-specific RAM component to be instantiated
-- explicitly to ensure that block RAM resources are used.
--
-- The synthesis report should always be checked to confirm that the
-- intended memory resources have been inferred.
--
--------------------------------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity stack is
    port (
        clock    : in  std_logic;
        reset    : in  std_logic;
        push     : in  std_logic;
        pop      : in  std_logic;
        load_sp  : in  std_logic;
        sp_in    : in  std_logic_vector(7 downto 0);
        data_in  : in  std_logic_vector(15 downto 0);
        sp_out   : out std_logic_vector(7 downto 0);
        data_out : out std_logic_vector(15 downto 0)
    );
end entity;

architecture rtl of stack is

    -- Stack RAM: 256 locations of 16 bits.
    type ram_type is array(0 to 255) of std_logic_vector(15 downto 0);
    signal ram : ram_type;

    -- Shared address arithmetic.
    signal adder : std_logic_vector(7 downto 0);
    signal add_a : std_logic_vector(7 downto 0);
    signal add_b : std_logic_vector(7 downto 0);

    -- Stack pointer and registered RAM output.
    signal sp      : std_logic_vector(7 downto 0);
    signal ram_out : std_logic_vector(15 downto 0);

    -- Push-data bypass registers.
    signal push_data : std_logic_vector(15 downto 0);
    signal push_reg  : std_logic;

    -- Register and RAM read enable.
    signal en : std_logic;

begin

    -- Calculate the next stack pointer and RAM address.
    --
    -- add_a = 0x01 for push, 0xFF for pop, otherwise 0x00.
    -- add_b = 0xFF for reset, sp_in for load_sp, otherwise SP.
    --
    -- The same result is used for both the SP update and RAM access.

    adder <= std_logic_vector(unsigned(add_a) + unsigned(add_b));

    add_a(7 downto 1) <= (others => pop);
    add_a(0) <= push or pop;

    add_b <= (others => '1') when reset = '1' else
             sp_in           when load_sp = '1' else
             sp;

    -- Enable state updates whenever a stack operation is requested.
    en <= push or pop or load_sp or reset;

    -- Current stack pointer.
    sp_out <= sp;

    -- Select the top-of-stack value.
    -- Use the bypass register following a push, otherwise the RAM output.
    data_out <= push_data when push_reg = '1' else ram_out;


    -- Stack pointer register.
    --
    -- The adder output becomes the new SP on the active clock edge.
    -- SP retains its value when no operation is requested.

    sp_register : process(clock)
    begin
        if rising_edge(clock) then
            if en = '1' then
                sp <= adder;
            end if;
        end if;
    end process;


    -- Stack memory.
    --
    -- Push writes to the incremented stack address.
    -- All other enabled operations read the selected stack address.
    --
    -- The registered RAM output retains its value when no read occurs.
    -- Reading during reset is permitted, although the resulting data
    -- is not considered valid.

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


    -- Top-of-stack bypass.
    --
    -- Following a push, push_reg selects push_data as the stack output.
    -- This avoids a separate RAM read to retrieve the newly written word.
    --
    -- Any subsequent enabled operation clears push_reg, selecting ram_out.
    -- Both registers retain their values while the stack is idle.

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

-- End of file