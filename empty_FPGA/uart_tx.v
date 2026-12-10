module uart_tx
(
    CLK, RSTn, TX_DATA, TX_START, UART_TX, TX_BUSY
);

    input CLK;
    input RSTn;
    input [7:0] TX_DATA;
    input TX_START;
    output reg UART_TX;
    output reg TX_BUSY;

    parameter CLK_FREQ = 50000000;
    parameter BAUD_RATE = 115200;
    parameter BIT_PERIOD = CLK_FREQ / BAUD_RATE;

    localparam IDLE  = 3'd0;
    localparam START = 3'd1;
    localparam DATA  = 3'd2;
    localparam STOP  = 3'd3;

    reg [2:0] state;
    reg [15:0] cnt;
    reg [2:0] bit_idx;
    reg [7:0] tx_data_r;

    always @(posedge CLK or negedge RSTn) begin
        if (!RSTn) begin
            state <= IDLE;
            UART_TX <= 1'b1;
            TX_BUSY <= 1'b0;
            cnt <= 16'd0;
            bit_idx <= 3'd0;
            tx_data_r <= 8'd0;
        end else begin
            case (state)
                IDLE: begin
                    UART_TX <= 1'b1;
                    TX_BUSY <= 1'b0;
                    cnt <= 16'd0;
                    bit_idx <= 3'd0;
                    if (TX_START) begin
                        tx_data_r <= TX_DATA;
                        UART_TX <= 1'b0;
                        state <= START;
                        TX_BUSY <= 1'b1;
                    end
                end

                START: begin
                    UART_TX <= 1'b0;
                    cnt <= cnt + 16'd1;
                    if (cnt == BIT_PERIOD - 1) begin
                        state <= DATA;
                        cnt <= 16'd0;
                        bit_idx <= 3'd0;
                    end
                end

                DATA: begin
                    UART_TX <= tx_data_r[bit_idx];
                    cnt <= cnt + 16'd1;
                    if (cnt == BIT_PERIOD - 1) begin
                        cnt <= 16'd0;
                        bit_idx <= bit_idx + 3'd1;
                        if (bit_idx == 3'd7)
                            state <= STOP;
                    end
                end

                STOP: begin
                    UART_TX <= 1'b1;
                    cnt <= cnt + 16'd1;
                    if (cnt == BIT_PERIOD - 1) begin
                        state <= IDLE;
                        TX_BUSY <= 1'b0;
                    end
                end

                default: state <= IDLE;
            endcase
        end
    end

endmodule
