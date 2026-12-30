%:include "fixtures/equal.h"
%:define STR(x) %:x
%:define JOIN(x,y) x %:%: y
%:define KEY2 14

int main(void)
<%
    int pair<::> = <% 5, JOIN(KEY,2) %>;
    if (pair<:1:> != 14) return 1;
    if (!equal(STR(<:), "<:")) return 2;
    return 0;
%>
