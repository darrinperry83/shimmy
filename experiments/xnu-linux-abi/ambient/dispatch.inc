/* This personality has no grantable ambient/inheritable capability state.
 * Report absence accurately; never acknowledge privilege grants or drops in
 * the separate effective/permitted/bounding capability APIs. */
static int64_t rd_linux_empty_ambient(arm_saved_state_t *state)
{
 uint64_t operation=get_saved_state_reg(state,1),capability=get_saved_state_reg(state,2);
 uint64_t extra=get_saved_state_reg(state,3)|get_saved_state_reg(state,4);
 if(operation==4)return (capability|extra)?-22:0;
 if(capability>40||extra)return -22;
 if(operation==1||operation==3)return 0;
 if(operation==2)return -1; /* No inheritable capability can authorize a raise. */
 return -22;
}
